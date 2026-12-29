/** Contextual controls for the rail toolbar. Native picker windows retain their
 * command callbacks, validation and keyboard shortcuts in both interfaces. */
static Panel construction;
static RailPreview plan;
static std::vector<RailChoice> choices;
static size_t choice = 0;
static std::string construction_key;
static constexpr int bridge_panel = 7, join_panel = 8;
static int mode = -1;

const RailPreview &ConstructionPreview()
{
	static const RailPreview none;
	return enabled && Available() && mode >= 0 ? plan : none;
}

static Window *ChoiceWindow(int kind)
{
	if (kind == bridge_panel) return FindWindowById(WindowClass::BuildBridge,TransportType::Rail);
	auto *w = FindWindowById(WindowClass::JoinStation,0);
	return IsRailJoin(w) ? w : nullptr;
}

static void Sketch(CGContextRef c, int x, int y, int tool, int index, int colour, bool semaphore = false)
{
	CGContextSaveGState(c);
	CGContextTranslateCTM(c,x,y);
	ColourFor(c,colour);
	CGContextSetLineWidth(c,1.8);
	CGContextSetLineCap(c,kCGLineCapRound);
	CGContextSetLineJoin(c,kCGLineJoinRound);
	auto stroke = [&](std::initializer_list<CGPoint> line) {
		CGContextAddLines(c,line.begin(),line.size());
		CGContextStrokePath(c);
	};
	if (tool == bridge_panel || tool == 3) {
		stroke({{-30,5},{30,5}});
		for (double dx : {-22.,22.}) stroke({{dx,5},{dx,11}});
		if (index >= 3 && index <= 5) {
			for (double dx : {-19.,19.}) stroke({{dx,5},{dx,-10}});
			stroke({{-30,5},{-19,-9},{-10,-3},{0,0},{10,-3},{19,-9},{30,5}});
			for (double dx : {-10.,10.}) stroke({{dx,-3},{dx,5}});
		} else if (index >= 6 && index <= 8) {
			stroke({{-30,5},{-19,-8},{-6,5},{6,5},{19,-8},{30,5}});
		} else if (index >= 10) {
			stroke({{-30,5},{-26,-5},{-20,-8},{20,-8},{26,-5},{30,5}});
		} else if (index) {
			stroke({{-29,5},{-20,-5},{20,-5},{29,5}});
			stroke({{-20,-5},{-10,5},{0,-5},{10,5},{20,-5}});
		} else {
			for (double dx : {-12.,0.,12.}) stroke({{dx,5},{dx,11}});
		}
	} else if (tool == 5) {
		stroke({{-11,7},{-11,-4},{0,-11},{11,-4},{11,7},{-11,7}});
		stroke({{-6,7},{-6,-2},{6,-2},{6,7}});
		CGContextTranslateCTM(c,23,0);
		CGContextRotateCTM(c,index*1.57079633-0.78539816);
		stroke({{-8,0},{8,0}}); stroke({{3,-5},{8,0},{3,5}});
	} else if (tool == 2) {
		stroke({{-6,11},{6,11}}); stroke({{0,11},{0,-10}});
		if (semaphore) {
			stroke({{0,-10},{12,-6},{12,-3},{0,-7}});
		} else {
			Card(c,-5,-11,10,14,colour,4);
			ColourFor(c,0xe6984c);
			CGContextFillEllipseInRect(c,CGRectMake(-2.5,-9,5,5));
			ColourFor(c,colour);
		}
		if (index == 1 || index == 3) stroke({{-6,5},{6,5}});
		if (index == 2 || index == 3) stroke({{7,-2},{7,8}});
		if (index >= 4) stroke({{-11,5},{-8,2},{-11,-1}});
		if (index == 5) stroke({{8,5},{12,5}});
	} else if (tool == 4) {
		for (double r : {7.,12.}) {
			CGContextMoveToPoint(c,-r,8); CGContextAddArc(c,0,8,r,3.141593,6.283185,0);
			CGContextStrokePath(c);
		}
	} else if (tool == 1) {
		stroke({{-16,4},{16,4}}); stroke({{-16,9},{16,9}});
		stroke({{-15,-4},{0,-10},{15,-4}}); stroke({{-10,-5},{-10,3}}); stroke({{10,-5},{10,3}});
	} else {
		for (double dx : {-10.,-5.,0.,5.,10.}) stroke({{dx-3,8},{dx+3,-8}});
		stroke({{-14,-5},{14,-5}}); stroke({{-14,5},{14,5}});
	}
	CGContextRestoreGState(c);
}

static constexpr int tool_header = 37;
static void UpdateConstruction(int w, int h, double s, Window *rail, int selected, bool remove)
{
	int old = mode;
	mode = selected;
	bool converting = rail && rail->IsWidgetLowered(WID_RAT_CONVERT_RAIL);
	if (converting) mode = 0;
	TileIndex prior = plan.start;
	plan = {};
	choices.clear();
	if (auto *bridge = ChoiceWindow(bridge_panel)) {
		mode = bridge_panel;
		plan.tool = WID_RAT_BUILD_BRIDGE;
		choices = RailBridgeChoices(bridge,plan);
	} else if (auto *join = ChoiceWindow(join_panel)) {
		mode = join_panel;
		plan.tool = WID_RAT_BUILD_STATION;
		choices = RailJoinChoices(join,plan);
	} else if (mode >= 0) {
		plan = EstimateRailPlacement(converting ? WID_RAT_CONVERT_RAIL : tools[mode]);
	}
	if (mode < 0) {
		if (construction.w) Dismiss(construction);
		construction_key.clear();
		return;
	}
	if (old != mode || choice >= choices.size() || prior != plan.start) choice = 0;
	if (!choices.empty()) plan.direction = choices[choice].id;
	auto *signals = FindWindowById(WindowClass::BuildSignal,TransportType::Rail);
	bool convert = signals && signals->IsWidgetLowered(WID_BS_CONVERT);
	int sig = to_underlying(_settings_client.gui.default_signal_type);
	int spacing = _settings_client.gui.drag_signals_density;
	std::string price = StrMakeValid(plan.price,{});
	std::string name = CurrentRailName();
	std::string key = fmt::format("{} {} {} {} {} {} {} {} {} {} {} {} {} {}",w,h,mode,remove,name,price,plan.blocked,
			plan.direction,plan.semaphore,sig,convert,spacing,choice,plan.start.base());
	key += plan.reason;
	key += fmt::format(" {} {} {}",converting,plan.end.base(),_settings_client.gui.station_dragdrop);
	for (const auto &option : choices) key += fmt::format("|{} {} {} {}",option.id,option.title,option.price,option.speed);
	if (construction_key == key) return;
	construction_key = key;
	Dismiss(construction);
	const bool choosing = mode >= bridge_panel;
	int height = choosing ? 149 : mode == 2 ? 136 : mode == 5 ? 102 : mode == 0 ? 85 : 55;
	if (!choosing) height += tool_header;
	int above = 82 + (mode == 1 && !remove ? 54 : 0);
	construction.Render((w-int(dock_width*s))/2,h-int((above+height)*s),dock_width,height,s,[&](auto c) {
		auto button = [&](int x, int y, int width, std::string text, bool active = false) {
			Card(c,x,y,width,28,active ? teal : 0xe7ecdf,8);
			ColourFor(c,active ? paper : ink);
			Text(c,x+width/2,y+14,text,13,width-6);
		};
		if (choosing) {
			ColourFor(c,ink);
			Text(c,104,22,mode == bridge_panel ? "Choose a bridge" : "Connect station",16,178);
			button(457,9,38,"×");
			if (choices.empty()) return;
			Text(c,300,22,fmt::format("{} of {}",choice+1,choices.size()),12,95);
			button(15,54,30,"‹");
			button(467,54,30,"›");
			for (size_t j = 0; j < 3; ++j) {
				size_t i = choice/3*3+j;
				if (i >= choices.size()) break;
				const auto &option = choices[i];
				int x = 50+138*j;
				Card(c,x,40,134,64,i == choice ? teal : 0xe7ecdf,9);
				int colour = i == choice ? paper : ink;
				Sketch(c,x+67,55,mode == bridge_panel ? mode : 1,option.id,colour);
				ColourFor(c,colour);
				Text(c,x+67,76,StrMakeValid(option.title,{}),13,124);
				if (mode == bridge_panel) Text(c,x+67,92,StrMakeValid(option.price+"  ·  "+option.speed,{}),12,123);
			}
			ColourFor(c,ink);
			Text(c,145,124,mode == bridge_panel ? StrMakeValid(choices[choice].speed,{}) : "Confirm station selection",13,244);
			button(285,110,210,mode == bridge_panel ? "Build  "+StrMakeValid(choices[choice].price,{}) : "Build station",true);
			return;
		}
		Card(c,4,4,dock_width-8,tool_header+3,ink,12);
		ColourFor(c,ink);
		CGContextFillRect(c,CGRectMake(4,26,dock_width-8,14));
		ColourFor(c,0xffcc80);
		Text(c,17,22,names[mode],16,105,true);
		Card(c,430,10,67,24,0x34554e,7);
		ColourFor(c,paper);
		Text(c,464,22,"Done",13,58);
		button(15,11+tool_header,26,"‹"); button(163,11+tool_header,26,"›");
		ColourFor(c,ink);
		Text(c,102,25+tool_header,name,13,116);
		static constexpr const char *tips[] = {"Drag between two tiles","Choose size, then place","Click a track or drag","Drag across a gap","Start on a slope","Choose the entrance","Drag to clear tiles"};
		std::string detail = plan.blocked ? (plan.reason.empty() ? std::string("Cannot build here") : plan.reason) : price.empty() ? tips[mode] :
				(mode == 3 ? "Estimate  " : "Cost  ")+price;
		if (mode == 1 && _settings_client.gui.station_dragdrop && !plan.blocked && !price.empty()) {
			detail = fmt::format("{} × {}   ·   {}",_thd.size.x/TILE_SIZE,_thd.size.y/TILE_SIZE,price);
		}
		bool can_remove = rail && !rail->IsWidgetDisabled(WID_RAT_REMOVE);
		ColourFor(c,plan.blocked ? 0xffb697 : paper);
		Text(c,270,22,StrMakeValid(detail,{}),14,295);
		CGContextTranslateCTM(c,0,tool_header);
		ColourFor(c,teal);
		Text(c,304,25,remove ? "Removal active" : mode==2 ? "Choose a signal type" : mode==1 ? "Platform settings below" : mode==5 ? "Entrance direction" : name.empty() ? "" : "Rail type  ‹  ›",13,211);
		if (can_remove) button(419,11,78,remove?"Build":"Remove",remove);
		else if (mode != 5 && mode != 2 && mode != 6) Sketch(c,454,23,mode,4,teal);
		if (mode == 0) button(15,46,482,converting ? "Convert existing rail  ·  Return to track laying" : "Convert existing rail to "+name,converting);
		if (mode == 2) {
			static constexpr const char *labels[] = {"Block","Entry","Exit","Combo","Path","One-way"};
			for (int i = 0; i < 6; ++i) {
				int x = 15+i*81;
				Card(c,x,45,77,46,i == sig ? teal : 0xe7ecdf,8);
				int colour = i == sig ? paper : ink;
				Sketch(c,x+38,60,2,i,colour,plan.semaphore);
				ColourFor(c,colour); Text(c,x+38,80,labels[i],12,71);
			}
			button(15,97,128,plan.semaphore ? "Semaphore" : "Light signal");
			button(150,97,84,"Convert",convert);
			button(249,97,32,"−"); button(465,97,32,"+");
			ColourFor(c,ink);
			Text(c,373,111,fmt::format("Spacing  ·  {} tiles",spacing),13,170);
		}
		if (mode == 5) {
			static constexpr const char *labels[] = {"NE","SE","SW","NW"};
			for (int i = 0; i < 4; ++i) {
				int x = 15+i*122;
				bool active = plan.direction == i;
				Card(c,x,46,116,43,active ? teal : 0xe7ecdf,9);
				Sketch(c,x+31,67,5,i,active ? paper : ink);
				ColourFor(c,active ? paper : ink); Text(c,x+87,67,labels[i],13,36);
			}
		}
	});
}

static bool ConstructionClick(int x, int y)
{
	if (!construction.Contains(x,y)) return false;
	int u = (x-construction.x)/construction.scale, v = (y-construction.y)/construction.scale;
	if (mode >= bridge_panel) {
		auto *w = ChoiceWindow(mode);
		if (!w) return true;
		if (u >= 457 && u < 495 && v >= 9 && v < 37) { w->Close(); return true; }
		if (choices.empty()) return true;
		if (v >= 40 && v <= 104) {
			if (u >= 15 && u < 45 && v >= 54 && v < 82) choice = (choice+choices.size()-1)%choices.size();
			else if (u >= 467 && u < 497 && v >= 54 && v < 82) choice = (choice+1)%choices.size();
			else if (u >= 50 && u < 464 && (u-50)%138 < 134 && v < 104) {
				size_t i = choice/3*3+(u-50)/138;
				if (i < choices.size()) choice = i;
			}
		} else if (v >= 110 && v < 138 && u >= 285 && u < 495) {
			if (mode == bridge_panel) AcceptRailBridge(w,choices[choice].id);
			else AcceptRailJoin(w,choices[choice].id);
		}
		return true;
	}
	auto *rail = FindWindowById(WindowClass::BuildToolbar,TransportType::Rail);
	if (!rail || mode < 0 || (!rail->IsWidgetLowered(tools[mode]) && !(mode == 0 && rail->IsWidgetLowered(WID_RAT_CONVERT_RAIL)))) return true;
	if (v < tool_header) {
		if (v>=10 && v<34 && u>=430 && u<497) ResetObjectToPlace();
		return true;
	}
	v -= tool_header;
	if (v >= 11 && v < 39) {
		if ((u >= 15 && u < 41) || (u >= 163 && u < 189)) CycleRailType(rail,u >= 163);
		if (u >= 419 && u < 497 && !rail->IsWidgetDisabled(WID_RAT_REMOVE)) rail->OnClick({},WID_RAT_REMOVE,1);
	} else if (mode == 0 && u>=15 && u<497 && v >= 46 && v < 74) {
		auto widget = rail->IsWidgetLowered(WID_RAT_CONVERT_RAIL) ? WID_RAT_AUTORAIL : WID_RAT_CONVERT_RAIL;
		if (!rail->IsWidgetDisabled(widget)) rail->OnClick({},widget,1);
	} else if (mode == 5 && v>=46 && v<89 && u >= 15 && u < 503 && (u-15)%122 < 116) {
		auto *w = FindWindowById(WindowClass::BuildDepot,TransportType::Rail);
		if (w) w->OnClick({},WID_BRAD_DEPOT_NE+(u-15)/122,1);
	} else if (mode == 2) {
		auto *w = FindWindowById(WindowClass::BuildSignal,TransportType::Rail);
		if (!w) return true;
		int base = plan.semaphore ? WID_BS_SEMAPHORE_NORM : WID_BS_ELECTRIC_NORM;
		if (v >= 45 && v < 91 && u >= 15 && u < 501 && (u-15)%81 < 77) w->OnClick({},base+(u-15)/81,1);
		if (v >= 97 && v < 125) {
			if (u >= 15 && u < 143) w->OnClick({},(plan.semaphore ? WID_BS_ELECTRIC_NORM : WID_BS_SEMAPHORE_NORM)+to_underlying(_settings_client.gui.default_signal_type),1);
			else if (u >= 150 && u < 234) w->OnClick({},WID_BS_CONVERT,1);
			else if (u >= 249 && u < 281) w->OnClick({},WID_BS_DRAG_SIGNALS_DENSITY_DECREASE,1);
			else if (u >= 465 && u < 497) w->OnClick({},WID_BS_DRAG_SIGNALS_DENSITY_INCREASE,1);
		}
	}
	return true;
}
