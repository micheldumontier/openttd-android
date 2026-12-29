/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file train_planner_build.cpp Buys suggested trains.
 *
 * This gives the same commands a player would, one after another, so it also works on
 * servers that do not know about it. Each command waits until the result of the one
 * before it is there.
 */

#include "stdafx.h"
#include "train_planner_build.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "console_func.h"
#include "core/backup_type.hpp"
#include "depot_cmd.h"
#include "depot_map.h"
#include "engine_base.h"
#include "engine_func.h"
#include "error.h"
#include "cargotype.h"
#include "gui.h"
#include "industry.h"
#include "newgrf_station.h"
#include "openttd.h"
#include "order_cmd.h"
#include "rail_cmd.h"
#include "rail_design_build.h"
#include "rail_map.h"
#include "settings_type.h"
#include "station_base.h"
#include "station_cmd.h"
#include "station_map.h"
#include "strings_func.h"
#include "timer/timer.h"
#include "timer/timer_game_calendar.h"
#include "timer/timer_window.h"
#include "town.h"
#include "track_func.h"
#include "train.h"
#include "train_cmd.h"
#include "vehicle_cmd.h"
#include "vehicle_gui.h"

#include "table/strings.h"

#include "video/cocoa/diorama.h"
#include "safeguards.h"

/** One of the commands to buy a train. */
struct PurchaseStep {
	std::function<bool()> is_ready; ///< Whether everything needed for it is there.
	std::function<bool()> give; ///< Gives the command.
};

/** A train that is being bought. */
struct Purchase {
	TrainPlan plan; ///< What to buy.
	CompanyID company; ///< Who buys it.
	std::deque<PurchaseStep> steps; ///< What still has to be done.
	bool expect_vehicle = false; ///< Whether the next vehicle that is built is ours.
	bool failed = false; ///< Whether a vehicle could not be built.
	VehicleID engine = VehicleID::Invalid(); ///< The new train.
	VehicleID part = VehicleID::Invalid(); ///< The last new wagon.
	uint waited = 0; ///< How often a step was not possible yet.
};

static std::unique_ptr<Purchase> _purchase; ///< The train that is being bought.

static constexpr std::chrono::milliseconds PURCHASE_INTERVAL{60}; ///< Time between commands; servers do not accept many at once.
static constexpr uint MAX_PURCHASE_WAIT = 250; ///< Give up after 15 seconds.

/** Get the station at a stop, once it is there. */
static StationID GetStopStation(const PlannedStop &stop)
{
	if (stop.kind == PlannedStop::Kind::Existing) return Station::IsValidID(stop.station) ? stop.station : StationID::Invalid();
	if (!IsRailStationTile(stop.tile) || !IsTileOwner(stop.tile, _local_company)) return StationID::Invalid();
	return GetStationIndex(stop.tile);
}

/** Get the new train, if it still exists. */
static Train *GetNewTrain()
{
	Train *v = Train::GetIfValid(_purchase->engine);
	return v != nullptr && v->owner == _purchase->company && v->IsFrontEngine() ? v : nullptr;
}

/** Make the order for one of the stops. */
static Order MakeStopOrder(const TrainPlan &plan, bool first)
{
	Order order;
	order.MakeGoToStation(GetStopStation(first ? plan.from : plan.to));
	order.SetNonStopType(OrderNonStopFlag::NonStop);
	order.SetStopLocation(_settings_client.gui.stop_location);
	if (first && plan.full_load) order.SetLoadType(OrderLoadType::FullLoadAny);
	if (!first && !plan.both_ways) order.SetLoadType(OrderLoadType::NoLoad);
	return order;
}

/** Find a train that does exactly the same already. */
static const Train *FindSameTrain(const TrainPlan &plan)
{
	if (plan.from.kind != PlannedStop::Kind::Existing || plan.to.kind != PlannedStop::Kind::Existing || plan.depot.IsNew()) return nullptr;
	const Order first = MakeStopOrder(plan, true), second = MakeStopOrder(plan, false);
	for (const Train *v : Train::Iterate()) {
		if (v->owner != _local_company || !v->IsFrontEngine() || v->vehstatus.Test(VehState::Crashed) || v->engine_type != plan.engine || v->GetNumOrders() != 2) continue;
		if (!v->GetOrder(0)->Equals(first) || !v->GetOrder(1)->Equals(second)) continue;
		uint wagons = 0;
		bool same = true;
		for (const Train *u = v->GetNextUnit(); u != nullptr; u = u->GetNextUnit()) {
			wagons++;
			same &= u->engine_type == plan.wagon && u->cargo_type == plan.cargo;
		}
		if (same && wagons == plan.wagons) return v;
	}
	return nullptr;
}

/** Collect everything that has to be done. */
static void AddPurchaseSteps(Purchase &purchase)
{
	static constexpr StringID ERR = STR_ERROR_TRAIN_PLANNER;
	const TrainPlan &plan = purchase.plan;
	auto always = []() { return true; };
	auto &steps = purchase.steps;

	if (const Train *same = FindSameTrain(plan); same != nullptr) {
		steps.push_back({always, [id = same->index]() {
			_purchase->expect_vehicle = true;
			return Command<Commands::CloneVehicle>::Post(ERR, CcCloneVehicle, _purchase->plan.depot.tile, id, true);
		}});
	} else {
		for (const PlannedStop *stop : {&plan.from, &plan.to}) {
			if (stop->kind == PlannedStop::Kind::Existing) continue;
			if (stop->kind == PlannedStop::Kind::Siding) {
				for (RailDesignStep &step : GetRailDesignSteps(stop->design_tile, plan.railtype, stop->design)) {
					steps.push_back({[step]() { return step.IsPossible(); }, step.build});
				}
				continue;
			}
			steps.push_back({always, [s = *stop, railtype = plan.railtype]() {
				return Command<Commands::BuildRailStation>::Post(ERR, s.tile, railtype, s.axis, 1, s.length, STAT_CLASS_DFLT, 0, NEW_STATION, true);
			}});
		}
		if (plan.depot.IsNew()) {
			steps.push_back({always, []() {
				const TrainPlan &p = _purchase->plan;
				return Command<Commands::BuildRailDepot>::Post(ERR, p.depot.tile, p.railtype, p.depot.dir);
			}});
			for (Track track : GetDepotTracks(plan.depot)) {
				steps.push_back({always, [track]() {
					const TrainPlan &p = _purchase->plan;
					return Command<Commands::BuildRail>::Post(ERR, p.depot.track, p.railtype, track, false);
				}});
			}
		}

		auto is_built = []() {
			const TrainPlan &p = _purchase->plan;
			if (GetStopStation(p.from) == StationID::Invalid() || GetStopStation(p.to) == StationID::Invalid() || !IsRailDepotTile(p.depot.tile)) return false;
			return !p.depot.IsNew() || (IsPlainRailTile(p.depot.track) && GetTrackBits(p.depot.track).All(GetDepotTracks(p.depot)));
		};
		steps.push_back({is_built, []() {
			const TrainPlan &p = _purchase->plan;
			const Engine *e = Engine::Get(p.engine);
			CargoType cargo = e->CanCarryCargo() && e->info.refit_mask.Test(p.cargo) ? p.cargo : INVALID_CARGO;
			_purchase->expect_vehicle = true;
			return Command<Commands::BuildVehicle>::Post(ERR, CcBuildPrimaryVehicle, p.depot.tile, p.engine, false, cargo, ClientID::Invalid);
		}});

		for (uint i = 0; i < plan.wagons; i++) {
			auto is_complete = []() {
				const Train *v = GetNewTrain();
				if (v == nullptr) return false;
				const Train *part = Train::GetIfValid(_purchase->part);
				return _purchase->part == VehicleID::Invalid() || (part != nullptr && part->First() == v);
			};
			steps.push_back({is_complete, []() {
				const TrainPlan &p = _purchase->plan;
				_purchase->expect_vehicle = true;
				return Command<Commands::BuildVehicle>::Post(ERR, CcBuildWagon, p.depot.tile, p.wagon, false, p.cargo, ClientID::Invalid);
			}});
			steps.push_back({[]() { return GetNewTrain() != nullptr && !_purchase->expect_vehicle && Train::IsValidID(_purchase->part); }, []() {
				/* Without the rest of the chain: the depot may have joined it with wagons of the player. */
				return Command<Commands::MoveRailVehicle>::Post(ERR, _purchase->plan.depot.tile, _purchase->part, GetNewTrain()->Last()->index, false);
			}});
		}

		for (int i = 0; i < 2; i++) {
			steps.push_back({[i]() {
				const Train *v = GetNewTrain();
				if (v == nullptr || v->GetNumOrders() != i) return false;
				const Train *part = Train::GetIfValid(_purchase->part);
				return part != nullptr && part->First() == v;
			}, [i]() {
				return Command<Commands::InsertOrder>::Post(ERR, _purchase->plan.depot.tile, _purchase->engine, static_cast<VehicleOrderID>(i), MakeStopOrder(_purchase->plan, i == 0));
			}});
		}
	}

	steps.push_back({[]() { return GetNewTrain() != nullptr && GetNewTrain()->GetNumOrders() == 2; }, []() {
		return Command<Commands::StartStopVehicle>::Post(ERR, GetNewTrain()->tile, _purchase->engine, false);
	}});
	steps.push_back({[]() { return GetNewTrain() != nullptr && !GetNewTrain()->vehstatus.Test(VehState::Stopped); }, []() {
		if (!Diorama::Inspect(Diorama::Item::Rail, GetNewTrain()->index.base())) ShowVehicleViewWindow(GetNewTrain());
		return true;
	}});
}

/** Something went wrong: sell what is no use, and tell the player. */
static void FailPurchase()
{
	std::unique_ptr<Purchase> purchase = std::move(_purchase);
	IConsolePrint(CC_DEBUG, "Buying a train stopped: {} steps left, waited {}, vehicle failed {}, engine {}, wagon {}", purchase->steps.size(), purchase->waited, purchase->failed, purchase->engine, purchase->part);
	auto sell = [&](VehicleID id) {
		const Train *v = Train::GetIfValid(id);
		if (v == nullptr || v->owner != purchase->company || !v->IsInDepot() || v->tile != purchase->plan.depot.tile) return;
		if (id == purchase->engine && !v->vehstatus.Test(VehState::Stopped)) return;
		Command<Commands::SellVehicle>::Post(v->tile, id, id == purchase->engine, false, ClientID::Invalid);
	};
	const Train *part = Train::GetIfValid(purchase->part);
	if (part != nullptr && part->First()->index != purchase->engine) sell(purchase->part);
	sell(purchase->engine);
	ShowErrorMessage(GetEncodedString(STR_ERROR_TRAIN_PLANNER), GetEncodedString(STR_ERROR_TRAIN_PLANNER_STOPPED), WarningLevel::Error);
}

/**
 * Give the next command, if that is possible already.
 * @return Whether something was done.
 */
static bool GiveNextCommand()
{
	if (_purchase == nullptr) return false;
	if (_game_mode != GameMode::Normal || _local_company != _purchase->company) {
		_purchase.reset();
		return false;
	}
	if (_purchase->failed) {
		FailPurchase();
		return false;
	}
	if (_purchase->steps.empty()) {
		_purchase.reset();
		return false;
	}
	PurchaseStep &step = _purchase->steps.front();
	if (!step.is_ready()) {
		if (++_purchase->waited >= MAX_PURCHASE_WAIT) FailPurchase();
		return false;
	}

	_purchase->waited = 0;
	auto give = std::move(step.give);
	_purchase->steps.pop_front();
	if (!give()) {
		if (_purchase != nullptr) FailPurchase();
		return false;
	}
	return true;
}

/** Go on with buying. */
static const IntervalTimer<TimerWindow> _purchase_timer = {PURCHASE_INTERVAL, [](auto) {
	GiveNextCommand();
}};

/** Whether a train is being bought. */
bool IsBuyingTrain()
{
	return _purchase != nullptr;
}

/**
 * Tell that a vehicle was built, or could not be built.
 * @param result The result of the command.
 * @param vehicle The new vehicle.
 * @return Whether it was for a suggested train, so nothing else has to be done with it.
 */
bool TrainPlannerBuilt(const CommandCost &result, VehicleID vehicle)
{
	if (_purchase == nullptr || !_purchase->expect_vehicle) return false;
	_purchase->expect_vehicle = false;
	if (result.Failed()) {
		IConsolePrint(CC_DEBUG, "Vehicle not built: {}", GetString(result.GetErrorMessage()));
		_purchase->failed = true;
	} else if (_purchase->engine == VehicleID::Invalid()) {
		_purchase->engine = vehicle;
	} else {
		_purchase->part = vehicle;
	}
	return true;
}

/**
 * Buy a suggested train, with everything it needs.
 * @param plan The suggestion.
 * @return Whether it was begun.
 */
bool BuyPlannedTrain(const TrainPlan &plan)
{
	auto refuse = [](StringID reason) {
		ShowErrorMessage(GetEncodedString(STR_ERROR_TRAIN_PLANNER), GetEncodedString(reason), WarningLevel::Error);
		return false;
	};
	if (_purchase != nullptr) return refuse(STR_ERROR_TRAIN_PLANNER_BUSY);
	if (!Company::IsValidID(_local_company)) return refuse(STR_ERROR_TRAIN_PLANNER_CHANGED);
	bool builds = plan.from.kind != PlannedStop::Kind::Existing || plan.to.kind != PlannedStop::Kind::Existing || plan.depot.IsNew();
	if (_pause_mode.Any() && !IsCommandAllowedWhilePaused(builds ? Commands::BuildRailStation : Commands::BuildVehicle)) return refuse(STR_ERROR_NOT_ALLOWED_WHILE_PAUSED);

	/* The game went on since the suggestion was made. */
	if (!IsEngineBuildable(plan.engine, VehicleType::Train, _local_company) || !IsEngineBuildable(plan.wagon, VehicleType::Train, _local_company)) return refuse(STR_ERROR_TRAIN_PLANNER_CHANGED);
	CommandCost from = CheckPlannedStop(plan.from, plan.railtype), to = CheckPlannedStop(plan.to, plan.railtype), depot = CheckPlannedDepot(plan.depot, plan.railtype);
	if (from.Failed() || to.Failed() || depot.Failed()) return refuse(STR_ERROR_TRAIN_PLANNER_CHANGED);
	Money price = plan.train_price + from.GetCost() + to.GetCost() + depot.GetCost();
	if (price > plan.price + plan.price / 20) return refuse(STR_ERROR_TRAIN_PLANNER_CHANGED);
	if (price > GetAvailableMoney(_local_company)) {
		ShowErrorMessage(GetEncodedString(STR_ERROR_TRAIN_PLANNER), GetEncodedString(STR_ERROR_NOT_ENOUGH_CASH_REQUIRES_CURRENCY, price), WarningLevel::Error);
		return false;
	}

	_purchase = std::make_unique<Purchase>();
	_purchase->plan = plan;
	_purchase->company = _local_company;
	AddPurchaseSteps(*_purchase);
	/* Without a server the results are there immediately. */
	if (!_networking) {
		while (GiveNextCommand()) {}
	}
	return true;
}

/** Get how to call a stop. */
std::string GetPlannedStopName(const PlannedStop &stop)
{
	if (stop.kind == PlannedStop::Kind::Existing) return GetString(STR_STATION_NAME, stop.station);
	if (Industry::IsValidID(stop.industry)) return GetString(STR_INDUSTRY_NAME, stop.industry);
	if (Town::IsValidID(stop.town)) return GetString(STR_TOWN_NAME, stop.town);
	return {};
}

static std::vector<std::pair<VehicleID, Money>> _console_trains; ///< Trains bought from the console, with the expected profit.

/**
 * Print suggestions, for testing. Also tells how the trains that were bought this way are doing.
 * @param style What to look for.
 * @param buy Number of suggestions to buy.
 */
void ConsolePlanTrains(PlanStyle style, std::optional<uint32_t> buy)
{
	/* Scheduled scripts run while no company is active. */
	AutoRestoreBackup cur_company(_current_company, _local_company);
	for (auto [id, expected] : _console_trains) {
		const Train *v = Train::GetIfValid(id);
		if (v == nullptr) {
			IConsolePrint(CC_DEFAULT, "TRAIN {} gone", id);
			continue;
		}
		uint cargo = 0, room = 0;
		for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
			cargo += u->cargo.StoredCount();
			room += u->cargo_cap;
		}
		/* Trains that use the first station too. */
		uint others = 0;
		for (const Train *t : Train::Iterate()) {
			if (!t->IsFrontEngine() || t == v || v->GetNumOrders() == 0) continue;
			if (std::ranges::any_of(t->Orders(), [v](const Order &o) { return o.IsType(OT_GOTO_STATION) && o.GetDestination() == v->GetOrder(0)->GetDestination(); })) others++;
		}
		IConsolePrint(CC_DEFAULT, "TRAIN {} date {} expected {} last {} this {} speed {} order {} stopped {} lost {} stuck {} breakdowns {} at {}x{} depot {} loading {} cargo {}/{} wait {} trains {}", id, TimerGameCalendar::year, static_cast<int64_t>(expected), static_cast<int64_t>(v->GetDisplayProfitLastYear()), static_cast<int64_t>(v->GetDisplayProfitThisYear()),
			v->GetDisplaySpeed(), v->cur_real_order_index, v->vehstatus.Test(VehState::Stopped), v->vehicle_flags.Test(VehicleFlag::PathfinderLost), v->flags.Test(VehicleRailFlag::Stuck), v->breakdowns_since_last_service, TileX(v->tile), TileY(v->tile), v->IsInDepot(), v->current_order.IsType(OT_LOADING), cargo, room, v->wait_counter, others);
	}

	uint trains = 0, halted = 0;
	Money last_year = 0;
	for (const Train *v : Train::Iterate()) {
		if (v->owner != _local_company || !v->IsFrontEngine()) continue;
		trains++;
		if (v->cur_speed == 0 && !v->current_order.IsType(OT_LOADING)) halted++;
		last_year += v->GetDisplayProfitLastYear();
	}
	IConsolePrint(CC_DEFAULT, "FLEET {} halted {} last {}", trains, halted, static_cast<int64_t>(last_year));

	TrainPlanner planner;
	auto start = std::chrono::steady_clock::now();
	planner.Start(style);
	uint steps = 0;
	int64_t longest = 0;
	for (bool done = false; !done; steps++) {
		auto before = std::chrono::steady_clock::now();
		done = planner.Step(std::chrono::milliseconds(4));
		longest = std::max<int64_t>(longest, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - before).count());
	}
	auto time = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
	IConsolePrint(CC_INFO, "PLANS company={} count={} time={}ms steps={} longest={}ms {}", _local_company, planner.GetPlans().size(), time, steps, longest, planner.GetProblem() == STR_NULL ? std::string{} : GetString(planner.GetProblem()));
	for (const TrainPlan &p : planner.GetPlans()) {
		IConsolePrint(CC_DEFAULT, "PLAN {} | {} -> {} | kinds {}{}{} | both {} full {} | {} + {}x {} | dist {} ticks {} amount {} | price {} profit {}",
			GetString(CargoSpec::Get(p.cargo)->name), GetPlannedStopName(p.from), GetPlannedStopName(p.to), to_underlying(p.from.kind), to_underlying(p.to.kind), p.depot.IsNew() ? "D" : "-",
			p.both_ways, p.full_load, GetString(STR_ENGINE_NAME, p.engine), p.wagons, GetString(STR_ENGINE_NAME, p.wagon), p.distance, p.ticks, p.amount, static_cast<int64_t>(p.price), static_cast<int64_t>(p.profit));
	}
	for (uint32_t i = 0; i < buy.value_or(0); i++) {
		/* Each train changes what is still possible. */
		planner.Start(style);
		while (!planner.Step(std::chrono::seconds(1))) {}
		if (i >= planner.GetPlans().size()) break;
		VehicleID id = VehicleID::Invalid();
		const TrainPlan &p = planner.GetPlans()[i];
		IConsolePrint(CC_DEFAULT, "TRAFFIC {}", planner.Describe(p));
		std::set<VehicleID> before;
		for (const Train *v : Train::Iterate()) before.insert(v->index);
		bool ok = BuyPlannedTrain(p);
		for (const Train *v : Train::Iterate()) {
			if (v->IsFrontEngine() && !before.contains(v->index)) id = v->index;
		}
		if (id != VehicleID::Invalid()) _console_trains.emplace_back(id, p.profit);
		IConsolePrint(CC_DEFAULT, "BOUGHT {} ok={} vehicle={} expected={}", i, ok, id, static_cast<int64_t>(p.profit));
	}
}
