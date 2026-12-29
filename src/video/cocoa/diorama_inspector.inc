/* Cocoa viewport overlay. Keep only IDs across ticks so selling a vehicle or
 * removing a station never leaves an object pointer in the interface. */
static Panel inspector, inbox;
static Item item = Item::None;
static uint32_t selection;
static std::string toast, query;
static bool searching, collapsed;
static size_t unread, page;
static constexpr size_t page_size = 3;
static uint64_t shown_revision;
static bool more_pages;
static std::array<size_t, page_size> articles;
static std::string panel_key, inbox_key;

static void Dismiss(Panel &p)
{
	if (p.w) AddDirtyBlock(p.x, p.y, p.x+p.w, p.y+p.h);
	p = {};
}

void ResetInspector()
{
	ResetDesk();
	item = Item::None;
	searching = false;
	unread = page = 0;
	query.clear();
	toast.clear();
	toast_time = 0;
	panel_key.clear();
	inbox_key.clear();
}

bool Notify(const NewsItem &news)
{
	if (!enabled || !Available()) return false;
	if (item != Item::News) {
		++unread;
		toast = StrMakeValid(news.GetStatusText(), StringValidationSetting::ReplaceTabCrNlWithSpace);
		toast_time = 5;
	}
	return true;
}

bool Inspect(Item kind, uint32_t id)
{
	if (!enabled || !Available()) return false;
	if (kind == Item::Tile) {
		TileIndex tile{id};
		if (!IsValidTile(tile)) return false;
		if (IsRailDepotTile(tile) && IsTileOwner(tile,_local_company)) {
			OpenDepot(tile);
			return true;
		}
		switch (GetTileType(tile)) {
			case TileType::Station:
				if (IsHangar(tile) || !Station::IsValidID(GetStationIndex(tile))) return false;
				return Inspect(Item::Station, GetStationIndex(tile).base());
			case TileType::Industry: return Inspect(Item::Industry, GetIndustryIndex(tile).base());
			case TileType::House: return Inspect(Item::Town, GetTownIndex(tile).base());
			default: return false;
		}
	}
	collapsed = false;
	item = kind;
	selection = id;
	searching = false;
	page = 0;
	if (kind == Item::News) {
		unread = 0;
		toast_time = 0;
		query.clear();
	}
	return true;
}

bool SearchKey(uint code, char32_t key)
{
	if (PanelKey(code,key)) return true;
	if (!searching || item != Item::News || !enabled || !Available()) return false;
	if (code == WKC_ESC || code == WKC_RETURN) {
		searching = false;
	} else if (code == WKC_BACKSPACE) {
		if (!query.empty()) {
			size_t i = query.size()-1;
			while (i && IsUtf8Part(query[i])) --i;
			query.resize(i);
		}
	} else if (key >= 32 && key != 127 && !(code & (WKC_META | WKC_CTRL))) {
		if (query.size() < 64) {
			auto [buf, count] = EncodeUtf8(key);
			query.append(buf, count);
		}
	} else {
		return false;
	}
	page = 0;
	return true;
}

struct Summary {
	std::string type, title, status;
	std::array<std::pair<std::string,std::string>, 3> rows;
	bool own = false, stopped = false;
};

static bool Describe(Summary &card, Item kind=item, uint32_t id=selection)
{
	switch (kind) {
		case Item::Rail: {
			const auto *v = Train::GetIfValid(VehicleID{id});
			if (!v || !v->IsFrontEngine()) return false;
			card.type = "TRAIN";
			card.title = GetString(STR_VEHICLE_NAME, v->index);
			card.stopped = v->vehstatus.Test(VehState::Stopped);
			card.own = v->owner == _local_company && !v->vehstatus.Test(VehState::Crashed);
			card.status = v->vehstatus.Test(VehState::Crashed) ? "Crashed" : card.stopped ? "Stopped" :
					v->current_order.IsType(OT_LOADING) ? "Loading" : v->GetDisplaySpeed() ? "Running" : "Waiting";
			if (v->GetDisplaySpeed()) card.status += "   ·   "+StrMakeValid(GetString(STR_PURCHASE_INFO_SPEED, PackVelocity(v->GetDisplaySpeed(),v->type)),{});
			uint load = 0, capacity = 0;
			for (const Train *car = v; car; car = car->Next()) {
				load += car->cargo.StoredCount();
				capacity += car->cargo_cap;
			}
			card.rows[0] = {"Destination", v->current_order.IsType(OT_GOTO_STATION) ?
					GetString(STR_STATION_NAME, v->current_order.GetDestination()) : v->current_order.IsType(OT_GOTO_DEPOT) ? "Depot" : "—"};
			card.rows[1] = {"On board", fmt::format("{} / {}",load,capacity)};
			card.rows[2] = {"Profit this year", StrMakeValid(GetString(STR_JUST_CURRENCY_LONG, v->GetDisplayProfitThisYear()), {})};
			return true;
		}
		case Item::Station: {
			const auto *st = Station::GetIfValid(StationID(id));
			if (!st) return false;
			card.type = "STATION";
			card.title = GetString(STR_STATION_NAME,st->index);
			card.status = GetString(STR_TOWN_NAME,st->town->index);
			uint total = 0, kinds = 0;
			for (const auto &g : st->goods) {
				total += g.TotalCount();
				if (g.TotalCount()) ++kinds;
			}
			card.rows[0] = {"Waiting", fmt::format("{} units",total)};
			card.rows[1] = {"Cargo types", fmt::format("{}",kinds)};
			card.rows[2] = {"Ownership", st->owner == _local_company ? "Your company" : "Other"};
			return true;
		}
		case Item::Town: {
			const auto *t = Town::GetIfValid(TownID(id));
			if (!t) return false;
			card.type = "TOWN";
			card.title = GetString(STR_TOWN_NAME,t->index);
			card.status = t->larger_town ? "City" : "Town";
			card.rows[0] = {"Population",fmt::format("{}",t->cache.population)};
			card.rows[1] = {"Houses",fmt::format("{}",t->cache.num_houses)};
			card.rows[2] = {"Nearby stations",fmt::format("{}",t->stations_near.size())};
			return true;
		}
		case Item::Industry: {
			const auto *i = Industry::GetIfValid(IndustryID(id));
			if (!i) return false;
			card.type = "INDUSTRY";
			card.title = GetString(STR_INDUSTRY_NAME,i->index);
			card.status = GetString(STR_TOWN_NAME,i->town->index);
			uint produced = 0, shipped = 0, waiting = 0;
			for (const auto &p : i->produced) {
				if (!IsValidCargoType(p.cargo)) continue;
				produced += p.history[LAST_MONTH].production;
				shipped += p.history[LAST_MONTH].transported;
				waiting += p.waiting;
			}
			card.rows[0] = {"Made last month",fmt::format("{}",produced)};
			card.rows[1] = {"Transported",fmt::format("{}",shipped)};
			card.rows[2] = {"Waiting",fmt::format("{}",waiting)};
			return true;
		}
		default: return false;
	}
}

static std::string ShortLine(const std::string &text, size_t limit)
{
	if (text.size() <= limit) return text;
	while (limit && IsUtf8Part(text[limit])) --limit;
	return text.substr(0,limit)+"…";
}

static void UpdateInspector(int w, int h, double s)
{
	int margin = int(10*s), top = int(64*s);
	std::string badge = unread ? fmt::format("News  {}", unread) : "News";
	std::string headline = toast_time > 0 && w>=h ? ShortLine(toast,56) : "";
	std::string key = fmt::format("{} {} {} {}",w,h,badge,headline);
	if (key != inbox_key) {
		inbox_key = key;
		Dismiss(inbox);
		inbox.Render(margin,top,headline.empty() ? 94 : 272,headline.empty() ? 38 : 65,s,[&](auto c) {
			ColourFor(c,teal);
			Text(c,47,18,badge,13,74);
			if (!headline.empty()) {
				ColourFor(c,ink);
				Text(c,136,41,headline,13,242);
			}
		});
	}

	Summary card;
	std::array<std::string,page_size> messages{}, dates{};
	size_t matches = 0;
	if (item == Item::News) {
		key = fmt::format("news {} {} {} {} {} {}",w,h,NewsRevision(),page,searching,query);
		if (key == panel_key) return;
		shown_revision = NewsRevision();
		card.type = "NEWS";
		articles.fill(SIZE_MAX);
		size_t index = 0;
		for (const auto &ni : GetNews()) {
			++index;
			auto text = StrMakeValid(ni.GetStatusText(),StringValidationSetting::ReplaceTabCrNlWithSpace);
			if (!query.empty() && !StrContainsIgnoreCase(text,query)) continue;
			size_t n = matches++;
			if (n < page*page_size || n >= (page+1)*page_size) continue;
			size_t row = n%page_size;
			messages[row] = ShortLine(text,76);
			dates[row] = GetString(STR_JUST_DATE_LONG,ni.date);
			articles[row] = index-1;
		}
		more_pages = (page+1)*page_size < matches;
		if (page && page*page_size >= matches) { page = 0; UpdateInspector(w,h,s); return; }
	} else if (!Describe(card)) {
		item = Item::None;
		Dismiss(inspector);
		panel_key.clear();
		return;
	}
	if (item != Item::News) {
		key = fmt::format("{} {} {} {} {} {} {}",w,h,card.type,card.title,card.status,card.own,card.stopped);
		for (const auto &[name,value] : card.rows) key += name+value;
		if (key == panel_key) return;
	}
	panel_key = key;
	Dismiss(inspector);
	inspector.Render(w-margin-int(284*s),h>w?int(123*s):top,284,collapsed ? 54 : 316,s,[&](auto c) {
		auto button = [&](int x, int y, int width, const std::string &text, bool active = false) {
			Card(c,x,y,width,32,active ? teal : 0xe7ecdf,9);
			ColourFor(c,active ? paper : ink);
			Text(c,x+width/2,y+16,text,13,width-8);
		};
		ColourFor(c,teal);
		Text(c,collapsed ? 105 : 62,24,collapsed && !card.title.empty() ? card.title : card.type,collapsed ? 14 : 12,collapsed ? 170 : 100);
		button(197,10,32,collapsed ? "+" : "−");
		button(235,10,32,"×");
		if (item == Item::News) {
			button(17,49,250,query.empty() ? (searching ? "Type to search…" : "Search messages") : query+(searching ? " │" : ""),searching);
			if (!matches) { ColourFor(c,ink); Text(c,142,166,"No messages",14,230); }
			for (size_t i = 0; i < page_size && articles[i] != SIZE_MAX; ++i) {
				int y = 96+i*58;
				ColourFor(c,teal);
				Text(c,142,y,dates[i],11,240);
				ColourFor(c,ink);
				const auto &message = messages[i];
				size_t split = message.size() > 38 ? message.rfind(' ',38) : std::string::npos;
				Text(c,142,y+16,message.substr(0,split),13,242);
				if (split != std::string::npos) Text(c,142,y+31,message.substr(split+1),13,242);
			}
			button(17,266,72,"Newer");
			ColourFor(c,ink);
			Text(c,142,282,fmt::format("{} / {}",page+1,std::max<size_t>(1,(matches+page_size-1)/page_size)),13,84);
			button(195,266,72,"Older");
			return;
		}
		ColourFor(c,ink);
		Text(c,142,67,card.title,21,250);
		ColourFor(c,teal);
		Text(c,142,93,card.status,14,244);
		Card(c,17,115,250,104,0xeff0e3,10);
		int y = 135;
		for (const auto &[label,value] : card.rows) {
			ColourFor(c,ink); Text(c,77,y,label,13,110);
			ColourFor(c,teal); Text(c,201,y,value,14,113);
			y += 32;
		}
		if (card.own) {
			button(17,226,78,"Follow",true);
			button(103,226,78,card.stopped ? "Start" : "Stop");
			button(189,226,78,"Depot");
			button(17,266,120,"Orders");
			button(147,266,120,"Details");
		} else {
			button(17,266,250,"Details",true);
		}
	});
}

static bool InspectorClick(int x, int y)
{
	if (inbox.Contains(x,y)) return Inspect(item == Item::News ? Item::None : Item::News,0);
	searching = false;
	if (item == Item::None || !inspector.Contains(x,y)) return false;
	int u = (x-inspector.x)/inspector.scale, v = (y-inspector.y)/inspector.scale;
	if (u >= 235 && v <= 42) { item = Item::None; return true; }
	if (v <= 42 && u >= 197 && u <= 229) {
		collapsed = !collapsed;
		panel_key.clear();
		return true;
	}
	if (collapsed) return true;
	if (item == Item::News) {
		if (v >= 49 && v < 81) searching = true;
		if (v >= 87 && v < 261 && shown_revision == NewsRevision()) {
			size_t n = articles[(v-87)/58];
			if (n < GetNews().size()) ReadArticle(*std::next(GetNews().begin(),n));
		}
		if (v >= 266 && v < 298) {
			if (u < 89 && page) --page;
			if (u >= 195 && more_pages) ++page;
		}
		return true;
	}
	Summary card;
	if (!Describe(card)) { item = Item::None; return true; }
	if (card.own) {
		const Train *train = Train::Get(VehicleID{selection});
		if (v >= 226 && v < 258) {
			if (u >= 17 && u < 95 && Eligible(train)) { subject = train->index; SelectShot(Shot::Follow,false); }
			if (u >= 103 && u < 181) StartStopVehicle(train,true);
			if (u >= 189 && u < 267) Command<Commands::SendVehicleToDepot>::Post(GetCmdSendToDepotMsg(train),train->index,DepotCommandFlags{},{});
		}
		if (v >= 266 && v < 298 && u >= 17 && u < 137) EditRoute(train->index);
		if (u < 147) return true;
	}
	if (v >= 266 && v < 298 && u >= 17 && u < 267) {
		Details(item,selection);
	}
	return true;
}
