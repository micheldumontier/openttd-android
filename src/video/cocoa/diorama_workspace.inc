/** Dispatch, depot planning and Atlas share one non-modal workspace. */
static Panel navigation, workspace;
static Desk desk = Desk::Closed;
static VehicleID route_id = VehicleID::Invalid();
static TrainPlan proposal;
static VehicleID recipient = VehicleID::Invalid();
static size_t first_row = 0, order_index = 0;
static StationID add_stop = StationID::Invalid();
static bool dirty_desk = true, confirm_purchase = false, confirm_delete = false;
static int layer = 0;
static bool regional = true;
static bool planning_stops = false;
static std::string feedback;
static FileList saves;
static std::optional<size_t> selection_to_load;
static constexpr int WIDTH = 646, HEIGHT = 392;
static constexpr const char *sections[] = {"Dispatch","Depot","Atlas","Menu"};
static constexpr Desk destinations[] = {Desk::Fleet,Desk::Depot,Desk::Atlas,Desk::Menu};

struct Control {
	int x, y, w, h;
	std::function<void()> action;
};
static std::vector<Control> controls;


static bool FrontPage() { return _game_mode == GameMode::Menu; }
static void Refresh()
{
	dirty_desk = true;
	if (FrontPage()) SetWindowDirty(WindowClass::SelectGame,0);
}

static std::string input;
static std::function<void()> submit;
static std::function<void()> changed;
static bool typing = false;
static void StopInput()
{
	capture = -1;
	ReleaseMovement();
	typing = false;
	input.clear();
	submit = changed = {};
}

static bool PanelKey(uint code, char32_t key)
{
	if (FindWindowByClass(WindowClass::ConfirmPopupQuery)) return false;
	if (desk == Desk::Closed || (!FrontPage() && (!enabled || !Available()))) return false;
	if (code == WKC_ESC) {
		if (typing) typing = false;
		else OpenDesk(Desk::Closed);
	} else if (!typing) {
		return false;
	} else if (code == WKC_RETURN) {
		auto apply = submit;
		if (apply) apply(); else typing = false;
	} else {
		if (code == WKC_BACKSPACE) {
			if (!input.empty()) {
				size_t i = input.size()-1;
				while (i && IsUtf8Part(input[i])) --i;
				input.resize(i);
			}
		} else if ((code & (WKC_CTRL | WKC_META)) && (key == 'a' || key == 'A')) {
			input.clear();
		} else if (key >= 32 && key < 0xf700 && key != 127 && input.size() < 120 && !(code & (WKC_CTRL | WKC_META))) {
			auto [buf,count] = EncodeUtf8(key);
			input.append(buf,count);
		} else return true;
		feedback.clear();
		if (changed) changed();
	}
	Refresh();
	return true;
}

static const IntSettingDesc *editing = nullptr;
static int category = -1;
static int menu_top = 0;
static double menu_delta = 0;
static constexpr int menu_rows = 8;
static constexpr int standard_tabs = 4;

static std::vector<SettingsPage*> Categories()
{
	std::vector<SettingsPage*> groups;
	for (auto *entry : GetSettingsTree().entries) {
		if (auto *group=dynamic_cast<SettingsPage*>(entry)) groups.push_back(group);
	}
	return groups;
}

struct ScrollBar {
	static constexpr int width = 17;
	int x, top, height, rows, last;

	int Thumb() const { return std::max(22, int(double(height)*rows/(last+rows))); }
	int Travel() const { return height-Thumb(); }
	int Position(int offset) const { return top+(last ? int(std::round(double(offset)*Travel()/last)) : 0); }

	void Draw(CGContextRef c, int offset, bool sidebar) const
	{
		if (!last) return;
		Card(c,x+6,top,5,height,sidebar?0x42635a:0xd7ddcf,2);
		Card(c,x+4,Position(offset),9,Thumb(),sidebar?0xf2cc87:teal,4);
	}
};

static ScrollBar list_bar{};
static double list_delta = 0;
static bool dragging_sidebar = false;

static bool HasMenuSidebar()
{
	return desk==Desk::Menu || desk==Desk::Keymap || desk==Desk::Display || desk==Desk::Scene ||
			desk==Desk::Settings || desk==Desk::Option;
}

static bool MenuPoint(int x,int y,bool check_hit,double &u,double &v)
{
	if (desk==Desk::Closed) return false;
	if (HasModalProgress() || FindWindowByClass(WindowClass::ConfirmPopupQuery)) return false;
	if (FrontPage()) {
		auto *w=FindWindowByClass(WindowClass::SelectGame);
		if (!w || !w->width || (check_hit && FindWindowFromPt(x,y)!=w)) return false;
		double scale=double(w->width)/WIDTH;
		u=(x-w->left)/scale;
		v=(y-w->top-(w->height-HEIGHT*scale)/2)/scale;
	} else {
		if (!enabled || !Available() || !workspace.w ||
				(check_hit && (!workspace.Contains(x,y) || FindWindowFromPt(x,y)!=GetMainWindow()))) return false;
		u=(x-workspace.x)/workspace.scale;
		v=(y-workspace.y)/workspace.scale;
	}
	return !check_hit || (u>=0 && u<WIDTH && v>=0 && v<HEIGHT);
}

static ScrollBar MenuBar(int count)
{
	ScrollBar bar{151,56,230,menu_rows,std::max(0,count-menu_rows)};
	menu_top=Clamp(menu_top,0,bar.last);
	return bar;
}

static ScrollBar ActiveBar(bool sidebar)
{
	if (!sidebar) return list_bar;
	if (!HasMenuSidebar()) return {};
	return MenuBar(int(Categories().size())+(FrontPage()?0:standard_tabs));
}

static void SetScrollOffset(bool sidebar, int value)
{
	if (sidebar) {
		if (menu_top==value) return;
		menu_top=value;
	} else {
		if (first_row==size_t(value)) return;
		first_row=value;
		if (desk==Desk::Route) {
			// Keep the target of the order editing buttons visible.
			order_index=std::clamp(order_index,first_row,first_row+list_bar.rows-1);
			confirm_delete=false;
		}
	}
	Refresh();
}

bool DragMenuScroll(int x,int y,bool start,double &grab)
{
	double u,v;
	if (!MenuPoint(x,y,start,u,v)) return false;
	// Keep the original bar captured even if the pointer crosses into the other pane.
	if (start) dragging_sidebar=u<175;
	auto bar=ActiveBar(dragging_sidebar);
	if (!bar.last) return false;
	if (start) {
		if (u<bar.x || u>=bar.x+bar.width || v<bar.top || v>=bar.top+bar.height) return false;
		(dragging_sidebar?menu_delta:list_delta)=0;
		int pos=bar.Position(dragging_sidebar?menu_top:int(first_row));
		grab=(v>=pos && v<pos+bar.Thumb())?v-pos:bar.Thumb()/2.;
	}
	double t=std::clamp((v-grab-bar.top)/bar.Travel(),0.,1.);
	SetScrollOffset(dragging_sidebar,int(std::round(t*bar.last)));
	return true;
}

bool ScrollMenu(int x,int y,double delta)
{
	double u,v;
	if (!MenuPoint(x,y,true,u,v)) return false;
	bool sidebar=u<175;
	auto bar=ActiveBar(sidebar);
	if (bar.last) {
		double &remainder=sidebar?menu_delta:list_delta;
		remainder+=delta;
		int step=int(remainder);
		remainder-=step;
		int offset=sidebar?menu_top:int(first_row);
		if (step) SetScrollOffset(sidebar,Clamp(offset+step,0,bar.last));
	}
	return true; // Never zoom the map through an open panel.
}

static size_t option_page = 0;
static DepotID order_depot = DepotID::Invalid();
static Item detail_type;
static uint32_t detail_id;
static void Details(Item type, uint32_t id)
{
	detail_type = type;
	detail_id = id;
	OpenDesk(Desk::Details);
}

static void SwitchRoute(Desk target)
{
	auto i = order_index;
	OpenDesk(target);
	order_index = i;
}

static int32_t ReadOption(const IntSettingDesc *sd)
{
	return sd->Read(ResolveObject(&GetGameSettings(),sd));
}

static void Adjust(const IntSettingDesc *sd,int64_t value)
{
	if (!sd->IsEditable()) return;
	auto [low,high] = sd->GetRange();
	if (!(value == 0 && sd->flags.Test(SettingFlag::GuiZeroIsSpecial))) {
		if (value < low || value > high || value > INT32_MAX) {
			feedback = fmt::format("Allowed range   {} – {}",low,high);
			return;
		}
	}
	if (value != ReadOption(sd) && !SetSettingValue(sd,int32_t(value))) {
		feedback = "This setting cannot be changed here";
		return;
	}
	feedback.clear();
}

static std::string SettingText(const IntSettingDesc *sd)
{
	auto [a,b] = sd->GetValueParams(ReadOption(sd));
	return StrMakeValid(GetString(sd->GetTitle(),STR_CONFIG_SETTING_VALUE,a,b),{});
}

static void ListOptions(const SettingsContainer &group,std::vector<const IntSettingDesc *> &out)
{
	for (auto *entry : group.entries) {
		if (auto *sub = dynamic_cast<SettingsPage *>(entry)) ListOptions(*sub,out);
		if (auto *leaf = dynamic_cast<SettingEntry *>(entry)) {
			auto *sd = leaf->setting;
			if (!sd) continue;
			out.push_back(sd);
		}
	}
}

static AbstractFileType browser_type=AbstractFileType::Savegame;

static bool BrowserFile(DetailedFileType type)
{
	if (browser_type==AbstractFileType::Heightmap) return type==DetailedFileType::HeightmapBmp || type==DetailedFileType::HeightmapPng;
	return type==DetailedFileType::GameFile;
}

static void ScanFiles()
{
	selection_to_load.reset();
	saves.BuildFileList(browser_type,SaveLoadOperation::Load,true);
	std::erase_if(saves,[](auto &f){
		auto type = f.type.detailed;
		return !BrowserFile(type) && type != DetailedFileType::FiosParent && type != DetailedFileType::FiosDirectory;
	});
	std::ranges::sort(saves,[](auto &a,auto &b){
		auto rank=[](auto &f){return BrowserFile(f.type.detailed) ? 0 : f.type.detailed == DetailedFileType::FiosParent ? 1 : 2;};
		if (rank(a) != rank(b)) return rank(a)<rank(b);
		if (rank(a)==0 && a.mtime!=b.mtime) return a.mtime>b.mtime;
		return a.name < b.name;
	});
	first_row = 0;
}

static void Files(SaveLoadOperation mode,AbstractFileType type=AbstractFileType::Savegame)
{
	browser_type=type;
	OpenDesk(Desk::Saves);
	ScanFiles();
	if (mode == SaveLoadOperation::Save) feedback = "Save a new copy or choose a custom name";
}

static std::string LoadChecked(const FiosItem &file)
{
	_load_check_data.Clear();
	auto status=SaveOrLoad(file.name,SaveLoadOperation::Check,DetailedFileType::GameFile,Subdirectory::None,false);
	if (status!=SaveLoadResult::Ok || _load_check_data.HasErrors()) { return "Unreadable or incompatible save"; }
	if (_load_check_data.HasNewGrfs() && _load_check_data.grf_compatibility!=GRFListCompatibility::AllGood) {
		return "Missing or changed NewGRFs. Check in Classic.";
	}
	_file_to_saveload.Set(file);
	_switch_mode=SwitchMode::LoadGame;
	OpenDesk(Desk::Closed);
	return {};
}

static void SaveCopy(const std::string &name)
{
	if (FrontPage() || FindWindowById(WindowClass::SaveLoad,0)) return;
	auto path = FiosMakeSavegameName(name);
	if (FioCheckFileExists(path,Subdirectory::None)) { feedback = "Name already used. Choose another."; return; }
	_file_to_saveload.name = path;
	_switch_mode = SwitchMode::SaveGame;
	OpenDesk(Desk::Closed);
}

static void NameFile(bool folder)
{
	OpenDesk(folder ? Desk::Folder : Desk::Name);
	typing = true;
	submit = [folder] {
		if (input.empty() || input.front()=='.' || input.back()==' ' || input.find_first_of("/\\:")!=std::string::npos) {
			feedback = "Enter a plain name without path separators";
			return;
		}
		if (!folder) return SaveCopy(input);
		if (FiosCreateDirectory(input) != DirectoryCreateResult::Success) {
			feedback = "Cannot create folder. Check name and permissions.";
			return;
		}
		Files(SaveLoadOperation::Load);
		feedback = "Folder created";
	};
}

static FiosItem chosen_file;
static std::string file_info;
static bool archive_confirm=false;

static void ReviewFile(size_t i)
{
	if (i>=saves.size()) return;
	chosen_file=saves[i];
	archive_confirm=false;
	OpenDesk(Desk::FileInfo);
	_load_check_data.Clear();
	auto result=SaveOrLoad(chosen_file.name,SaveLoadOperation::Check,DetailedFileType::GameFile,Subdirectory::None,false);
	auto &meta=_load_check_data;
	file_info=result==SaveLoadResult::Ok && !meta.HasErrors() && meta.checkable ?
		fmt::format("{}   ·   {} × {}   ·   Companies {}   ·   NewGRFs {}",GetString(STR_JUST_DATE_LONG,meta.current_date),meta.map_size_x,meta.map_size_y,meta.companies.size(),meta.grfconfig.size()) : "Cannot read game information";
}

static void MoveSave(bool archive)
{
	auto &source=chosen_file.name;
	if (!StrEndsWithIgnoreCase(source,".sav") || !FioCheckFileExists(source,Subdirectory::None)) {
		feedback="The original save is no longer available";
		return;
	}
	if (FioCheckFileExists(source+".title",Subdirectory::None)) { feedback="This save uses a separate title file"; return; }
	std::string destination;
	if (archive) {
		if (!archive_confirm) { archive_confirm=true; feedback="Move this save into the Archive folder?"; return; }
		auto result=FiosCreateDirectory("Archive");
		if (result!=DirectoryCreateResult::Success && result!=DirectoryCreateResult::AlreadyExists) { feedback="Cannot create archive folder"; return; }
		destination=FiosGetCurrentPath()+"Archive/"+source.substr(source.rfind('/')+1);
	} else {
		if (input.empty() || input.front()=='.' || input.back()==' ' || input.find_first_of("/\\:")!=std::string::npos) {
			feedback="Use a plain file name without path separators";
			return;
		}
		destination=FiosMakeSavegameName(input);
	}
	// Exclusive rename protects files created after the folder scan.
#ifdef __ANDROID__
	// The libc wrapper is only available from Android 11.
	if (syscall(SYS_renameat2,AT_FDCWD,source.c_str(),AT_FDCWD,destination.c_str(),RENAME_NOREPLACE)!=0) {
#else
	if (renamex_np(source.c_str(),destination.c_str(),RENAME_EXCL)!=0) {
#endif
		feedback=errno==EEXIST?"Name already in use":"Cannot move file. Check permissions.";
		return;
	}
	Files(SaveLoadOperation::Load);
	feedback=archive?"Moved to Archive":"Save renamed";
}

static std::string article_text,article_date;
static std::vector<TileIndex> locations;
static void ReadArticle(const NewsItem &news)
{
	article_text=StrMakeValid(news.GetStatusText(),StringValidationSetting::ReplaceTabCrNlWithSpace);
	article_date=GetString(STR_JUST_DATE_LONG,news.date);
	locations.clear();
	for (auto &ref:{news.ref1,news.ref2}) {
		auto tile=std::visit([](auto value)->TileIndex{
			using T=decltype(value);
			if constexpr (std::is_same_v<T,TileIndex>) return value;
			if constexpr (std::is_same_v<T,StationID>) { if (auto *s=Station::GetIfValid(value)) return s->xy; }
			if constexpr (std::is_same_v<T,TownID>) { if (auto *t=Town::GetIfValid(value)) return t->xy; }
			if constexpr (std::is_same_v<T,IndustryID>) { if (auto *i=Industry::GetIfValid(value)) return i->location.tile; }
			if constexpr (std::is_same_v<T,VehicleID>) { if (auto *v=Vehicle::GetIfValid(value)) return v->tile; }
			return INVALID_TILE;
		},ref);
		if (tile!=INVALID_TILE && IsValidTile(tile)) locations.push_back(tile);
	}
	OpenDesk(Desk::Article);
}

static VehicleID order_source=VehicleID::Invalid();
static int clone_choice=-1;

static void ResetDesk()
{
	desk = Desk::Closed;
	StopInput();
	route_id = VehicleID::Invalid();
	proposal = {};
	recipient = VehicleID::Invalid();
	saves.clear();
	add_stop = StationID::Invalid();
	controls.clear();
	list_bar={};
	feedback.clear();
	dirty_desk = true;
}

static void OpenDesk(Desk target)
{
	StopInput();
	if (target != Desk::Closed && !FrontPage()) {
		StopCamera();
		if (_thd.GetCallbackWnd() && _thd.place_mode != HT_NONE) ResetObjectToPlace();
		CloseWindowById(WindowClass::BuildBridge,TransportType::Rail);
		if (IsRailJoin(FindWindowById(WindowClass::JoinStation,0))) CloseWindowById(WindowClass::JoinStation,0);
		item = Item::None;
		searching = false;
	}
	if (target==Desk::Menu || (FrontPage() && target==Desk::Settings && desk!=Desk::Option && desk!=Desk::Settings)) {menu_top=0;menu_delta=0;}
	if (target == Desk::Depot) planning_stops = false;
	if (target == Desk::Depot && !proposal.wagons) { proposal.wagons = 2; proposal.both_ways = true; }
	clone_choice=-1;
	desk = target;
	list_bar={};
	list_delta=0;
	first_row = order_index = 0;
	confirm_purchase = confirm_delete = false;
	feedback.clear();
	Refresh();
}

static bool quitting = false;
static void (*confirm_exit)(Window *, bool) = nullptr;

bool PresentExit(bool quit, void (*confirm)(Window *, bool))
{
	if (!enabled || !Available() || FindWindowByClass(WindowClass::ConfirmPopupQuery) ||
			FindWindowByClass(WindowClass::QueryString) || FindWindowByClass(WindowClass::SaveLoad)) return false;
	quitting=quit;
	confirm_exit=confirm;
	OpenDesk(Desk::Leave);
	return true;
}

// Remove only the date suffix written by CopyName, preserving numbers in custom titles.
static std::string SaveTitle(std::string_view path)
{
	path.remove_prefix(path.find_last_of('/')+1);
	if (!StrEndsWithIgnoreCase(path,".sav")) return {};
	path.remove_suffix(4);
	constexpr std::string_view format=" 0000-00-00 00.00.00";
	while (path.size()>format.size()) {
		auto suffix=path.substr(path.size()-format.size());
		if (!std::equal(format.begin(),format.end(),suffix.begin(),[](char f,char c){
			return f=='0' ? c>='0' && c<='9' : f==c;
		})) break;
		path.remove_suffix(format.size());
	}
	return std::string(path);
}

static std::string CopyName()
{
	auto now=std::time(nullptr);
	char stamp[32]{};
	std::strftime(stamp,sizeof(stamp),"%Y-%m-%d %H.%M.%S",std::localtime(&now));
	auto title=SaveTitle(_file_to_saveload.name);
	if (title.empty() || _file_to_saveload.ftype.abstract!=AbstractFileType::Savegame || _networking) title="Diorama";
	return fmt::format("{} {}",title,stamp);
}

static void FinishExit(bool save)
{
	if (desk!=Desk::Leave || !confirm_exit || _switch_mode!=SwitchMode::None) return;
	if (save) {
		// Wait for the write result before letting the game unload the current map.
		auto name=FioFindDirectory(Subdirectory::Save)+CopyName()+".sav";
		if (FioCheckFileExists(name,Subdirectory::None) ||
				SaveOrLoad(name,SaveLoadOperation::Save,DetailedFileType::GameFile,Subdirectory::None,false)!=SaveLoadResult::Ok) {
			feedback="Could not save. Try again or go back to Save game.";
			return;
		}
	}
	OpenDesk(Desk::Closed);
	confirm_exit(nullptr,true);
}

static void OpenDepot(TileIndex tile)
{
	proposal = {};
	proposal.depot.tile = tile;
	proposal.wagons = 2;
	proposal.both_ways = true;
	OpenDesk(Desk::Depot);
}

static void EditRoute(VehicleID id)
{
	route_id = id;
	OpenDesk(Desk::Route);
}

static const Train *OwnTrain(VehicleID id)
{
	const Train *t = Train::GetIfValid(id);
	return t && t->owner == _local_company && t->IsFrontEngine() ? t : nullptr;
}

static void Locate(Item kind, uint32_t id, TileIndex tile)
{
	OpenDesk(Desk::Closed);
	if (tile != INVALID_TILE && IsValidTile(tile)) ScrollMainWindowToTile(tile,true);
	Inspect(kind,id);
}

static std::string Cash(Money amount)
{
	return StrMakeValid(GetString(STR_JUST_CURRENCY_LONG,amount),{});
}

static std::vector<StationID> Stops()
{
	std::vector<StationID> result;
	for (auto *st : Station::Iterate()) {
		if (st->owner == _local_company && st->facilities.Test(StationFacility::Train)) result.push_back(st->index);
	}
	return result;
}

template <typename T>
static T Cycle(const std::vector<T> &values, T active, int step)
{
	auto it = std::ranges::find(values,active);
	if (it == values.end()) return values.front();
	int n = values.size();
	return values[(it-values.begin()+step+n)%n];
}

static int desk_x,desk_y;
struct Sheet {
	CGContextRef c;
	void Label(int x, int y, int width, std::string text, int size = 13, int colour = ink)
	{
		ColourFor(c,colour);
		Text(c,x+width/2,y,StrMakeValid(text,{}),size,width-6);
	}

	void Button(int x, int y, int w, std::string text, std::function<void()> action, bool active = false, int h = 30)
	{
		Card(c,x,y,w,h,active ? teal : 0xe7ecdf,8);
		Label(x,y+h/2,w,text,13,active ? paper : ink);
		controls.push_back({x,y,w,h,std::move(action)});
	}

	void Header(std::string title, std::string subtitle)
	{
		Card(c,4,4,638,51,ink,13);
		Title(21,30,175,title,18,0xffcc80);
		Title(204,30,367,subtitle,14,paper);
		Button(591,17,36,"×",[]{OpenDesk(Desk::Closed);});
	}

	template <typename T>
	void Picker(int x,int y,int w,std::string title,const std::vector<T> &values,T &current)
	{
		Card(c,x,y,w,32,0xeff0e3,8);
		Label(x+34,y+16,w-68,title);
		for (int step : {-1,1}) {
			T next = Cycle(values,current,step);
			Button(step < 0 ? x : x+w-32,y,32,step < 0 ? "‹" : "›",[&current,next] {
				clone_choice=-1;
				current = next;
				confirm_purchase = false;
				feedback.clear();
			},false,32);
		}
	}

	void ListScroll(size_t count,int rows=5,int top=106,int bottom=332,bool footer=true)
	{
		list_bar={623,top,bottom-top,rows,std::max(0,int(count)-rows)};
		first_row=std::min(first_row,size_t(list_bar.last));
		list_bar.Draw(c,int(first_row),false);
		if (footer) Label(280,357,256,count?fmt::format("{}–{} of {}",first_row+1,std::min(count,first_row+rows),count):"No matches",13,teal);
	}

	void Row(int y,std::string name,std::string metric)
	{
		Card(c,196,y,426,41,0xeff0e3,8);
		Title(207,y+13,211,StrMakeValid(name,{}),14);
		Title(207,y+29,211,StrMakeValid(metric,{}),12,teal);
	}

	void Dispatch()
	{
		Sidebar("Dispatch",1);
		static constexpr const char *tabs[]={"Fleet","Stations","Finances","Towns","Industries"};
		for(int i=0;i<5;++i){
			auto target=static_cast<Desk>(to_underlying(Desk::Fleet)+i);
			Link(69+43*i,tabs[i],desk==target,[target]{OpenDesk(target);});
		}
		Title(196,33,380,tabs[to_underlying(desk)-to_underlying(Desk::Fleet)],22);
		const auto *company = Company::Get(_local_company);
		if (desk == Desk::Economy) {
			auto &infra = company->infrastructure;
			auto &q = company->cur_economy;
			for (int i = 0; i < 3; ++i) {
				Card(c,196+145*i,109,135,75,0xe7ecdf,10);
				Label(196+145*i,129,135,i == 0 ? "Cash" : i == 1 ? "Loan" : "Quarter balance",13,teal);
				Label(196+145*i,159,135,Cash(i == 0 ? company->money : i == 1 ? company->current_loan : q.income+q.expenses),21);
			}
			Label(196,207,425,fmt::format("This quarter     ·     Income {}     ·     Expenses {}",Cash(q.income),Cash(q.expenses)));
			Label(196,241,425,fmt::format("{} rail pieces     ·     {} signals     ·     {} station tiles     ·     {} road pieces",infra.GetRailTotal(),infra.signal,infra.station,infra.GetRoadTotal()),14,teal);
			Label(196,273,425,company->num_valid_stat_ent ? "Last quarter     ·     Company value "+Cash(company->old_economy[0].company_value) : "Company valuation available after the first quarter");
			Button(196,314,128,"Borrow one step",[]{Command<Commands::IncreaseLoan>::Post(STR_ERROR_CAN_T_BORROW_ANY_MORE_MONEY,LoanCommand::Interval,0);});
			Button(332,314,128,"Repay one step",[]{Command<Commands::DecreaseLoan>::Post(STR_ERROR_CAN_T_REPAY_LOAN,LoanCommand::Interval,0);});
			Button(468,314,153,"Financial statements",[]{OpenDesk(Desk::Accounts);},true);
			return;
		}
		Field(196,60,336,"Search by name");
		changed=[]{first_row=0;};
		Button(540,62,81,"×",[]{StopInput();first_row=0;});
		size_t count = 0;
		auto row = [&](const std::string &name) {
			if (!input.empty() && !StrContainsIgnoreCase(name,input)) return 0;
			size_t i = count++;
			return i >= first_row && i < first_row+5 ? 107+int(i-first_row)*46 : 0;
		};
		if (desk == Desk::Fleet) {
			for (const Train *t : Train::Iterate()) {
				if (!OwnTrain(t->index)) continue;
				auto name=GetString(STR_VEHICLE_NAME,t->index);
				int y = row(name);
				if (!y) continue;
				auto id = t->index;
				std::string state = t->vehstatus.Test(VehState::Crashed) ? "Crashed" : t->vehstatus.Test(VehState::Stopped) ? "Stopped" :
						t->current_order.IsType(OT_LOADING) ? "Loading" : t->GetDisplaySpeed() ? "Running" : "Waiting";
				Row(y,name,state+"  ·  "+Cash(t->GetDisplayProfitThisYear()));
				Button(437,y+5,84,"Inspect",[id]{if (auto *v = OwnTrain(id)) Locate(Item::Rail,id.base(),v->tile);});
				Button(530,y+5,88,"Route",[id]{EditRoute(id);},true);
			}
			if (!count && input.empty()) Button(260,172,280,"Plan your first train",[]{OpenDesk(Desk::Depot);},true);
		} else if (desk == Desk::Stations) {
			for (const Station *st : Station::Iterate()) {
				if (st->owner != _local_company || !st->IsInUse()) continue;
				auto name=GetString(STR_STATION_NAME,st->index);
				int y = row(name);
				if (!y) continue;
				uint waiting = 0;
				for (const auto &g : st->goods) waiting += g.TotalCount();
				Row(y,name,fmt::format("{} units waiting",waiting));
				Button(444,y+5,172,"Locate station",[id=st->index]{if (auto *v = Station::GetIfValid(id)) Locate(Item::Station,id.base(),v->xy);});
			}
		} else if (desk == Desk::Towns) {
			for (const auto *town : Town::Iterate()) {
				auto name=GetString(STR_TOWN_NAME,town->index);
				int y = row(name);
				if (!y) continue;
				Row(y,name,fmt::format("{} residents",town->cache.population));
				Button(444,y+5,172,"Locate town",[id=town->index]{if (auto *v = Town::GetIfValid(id)) Locate(Item::Town,id.base(),v->xy);});
			}
		} else {
			for (const auto *ind : Industry::Iterate()) {
				auto name=GetString(STR_INDUSTRY_NAME,ind->index);
				int y = row(name);
				if (!y) continue;
				uint made = 0;
				for (const auto &p : ind->produced) made += p.history[LAST_MONTH].production;
				Row(y,name,fmt::format("{} made last month",made));
				Button(444,y+5,172,"Locate industry",[id=ind->index]{if (auto *v = Industry::GetIfValid(id)) Locate(Item::Industry,id.base(),v->location.GetCentreTile());});
			}
		}
		ListScroll(count);
	}

	void Stock()
	{
		auto tile=proposal.depot.tile;
		DepotSide();
		Title(196,33,380,"Manage stock",22);
		if (!IsValidTile(tile) || !IsRailDepotTile(tile) || !IsTileOwner(tile,_local_company)) {
			Title(196,123,420,"Select an existing depot under Train setup.");return;
		}
		std::vector<VehicleID> engines, wagons;
		for (auto *t:Train::Iterate()) {
			if (t->owner!=_local_company || t->tile!=tile || t->Previous() || !t->IsStoppedInDepot()) continue;
			if (t->IsFrontEngine()) engines.push_back(t->index);
			for (auto *u=t;u;u=u->GetNextUnit()) if (u->IsWagon()) wagons.push_back(u->index);
		}
		if (engines.empty()) Label(196,79,425,"Stop a train here to attach wagons");
		else {
			recipient=Cycle(engines,recipient,0);
			Picker(196,63,425,"Attach to "+GetString(STR_VEHICLE_NAME,recipient),engines,recipient);
		}
		// Moving a wagon changes the chain traversal order. Keep the same row under the pointer.
		std::ranges::sort(wagons,{},[](VehicleID id){return id.base();});
		ListScroll(wagons.size());
		if (wagons.empty()) Label(196,195,425,"No wagons parked at this depot",16);
		for (size_t i=first_row; i<std::min(first_row+5,wagons.size()); ++i) {
			auto id=wagons[i];
			auto *wagon=Train::Get(id);
			auto *head=wagon->First();
			auto source=head->index;
			int y=106+46*(i-first_row);
			Row(y,GetString(STR_ENGINE_NAME,wagon->engine_type),head->IsFrontEngine()?GetString(STR_VEHICLE_NAME,source):"Loose wagon");
			auto move=[id,tile,source](VehicleID target) {
				auto *u=Train::GetIfValid(id);
				if (!u || !u->IsWagon() || u->owner!=_local_company || u->tile!=tile || u->First()->index!=source || !u->First()->IsStoppedInDepot()) return;
				auto *dest=OwnTrain(target);
				if (target!=VehicleID::Invalid() && (!dest || dest->tile!=tile || !dest->IsStoppedInDepot())) return;
				Command<Commands::MoveRailVehicle>::Post(STR_ERROR_CAN_T_MOVE_VEHICLE,tile,id,dest?dest->Last()->index:VehicleID::Invalid(),false);
			};
			if (head->IsFrontEngine()) Button(432,y+5,87,"Detach",[move]{move(VehicleID::Invalid());});
			if (!engines.empty() && source!=recipient) Button(527,y+5,91,"Attach",[move,to=recipient]{move(to);},true);
		}
	}

	void DepotSide()
	{
		Sidebar("Depot",5);
		Link(72,"Train setup",desk==Desk::Depot && !planning_stops,[]{OpenDesk(Desk::Depot);});
		Link(116,"Route & cost",desk==Desk::Depot && planning_stops,[]{OpenDesk(Desk::Depot);planning_stops=true;});
		Link(188,"Manage stock",desk==Desk::Stock,[]{OpenDesk(Desk::Stock);});
		Link(232,"View fleet",false,[]{OpenDesk(Desk::Fleet);});
	}

	void DepotPlan()
	{
		DepotSide();
		Title(196,33,380,planning_stops?"Route & cost":"Train setup",22);
		auto &p = proposal;
		std::vector<TileIndex> depots;
		for (const auto *d : Depot::Iterate()) if (IsRailDepotTile(d->xy) && IsTileOwner(d->xy,_local_company)) depots.push_back(d->xy);
		if (depots.empty()) {
			Label(196,162,425,"Build a rail depot to purchase a train.",17);
			Button(284,204,247,"Place depot",[]{OpenDesk(Desk::Closed); auto *w = ShowBuildRailToolbar(_last_built_railtype); if (w && !w->IsWidgetDisabled(WID_RAT_BUILD_DEPOT)) w->OnClick({},WID_RAT_BUILD_DEPOT,1);},true);
			return;
		}
		p.depot.tile = Cycle(depots,p.depot.tile,0);
		auto tile = p.depot.tile;
		p.railtype = GetRailType(tile);
		Title(196,72,100,"Depot",13,teal);
		Picker(286,56,335,GetString(STR_DEPOT_NAME,VehicleType::Train,Depot::GetByTile(tile)->index),depots,p.depot.tile);
		std::vector<EngineID> engines, wagons;
		for (const Engine *e : Engine::IterateType(VehicleType::Train)) {
			if (!IsEngineBuildable(e->index,VehicleType::Train,_local_company)) continue;
			auto &r = e->VehInfo<RailVehicleInfo>();
			if (r.railveh_type == RailVehicleType::Wagon) {
				if (IsCompatibleRail(r.railtypes,p.railtype) && IsValidCargoType(e->GetDefaultCargoType())) wagons.push_back(e->index);
			} else if (e->GetPower() && HasPowerOnRail(r.railtypes,p.railtype)) engines.push_back(e->index);
		}
		if (engines.empty() || wagons.empty()) { Label(196,191,425,"No compatible train and wagon combinations are available."); return; }
		p.engine = Cycle(engines,p.engine,0);
		if (p.wagon == EngineID::Invalid()) {
			for (auto id : wagons) {
				if (Engine::Get(id)->GetDefaultCargoType() == GetCargoTypeByLabel(CT_PASSENGERS)) { p.wagon = id; break; }
			}
		}
		p.wagon = Cycle(wagons,p.wagon,0);
		const Engine *engine = Engine::Get(p.engine), *wagon = Engine::Get(p.wagon);
		p.cargo = wagon->GetDefaultCargoType();
		p.train_price = p.price = engine->GetCost()+wagon->GetCost()*int64_t(p.wagons);
		if (!planning_stops) {
			Title(196,120,88,"Engine",13,teal);
			Picker(286,104,335,GetString(STR_ENGINE_NAME,p.engine),engines,p.engine);
			Title(286,152,335,GetString(STR_PURCHASE_INFO_SPEED,PackVelocity(engine->GetDisplayMaxSpeed(),VehicleType::Train))+"  ·  "+Cash(engine->GetCost()),13,teal);
			Title(196,192,88,"Wagon",13,teal);
			Picker(286,176,335,GetString(STR_ENGINE_NAME,p.wagon),wagons,p.wagon);
			Title(286,224,335,fmt::format("{}  ·  {} capacity",GetString(CargoSpec::Get(p.cargo)->name),wagon->GetDisplayDefaultCapacity()*p.wagons),13,teal);
			Button(196,249,34,"−",[]{if(proposal.wagons>1)--proposal.wagons;});
			Label(231,264,103,fmt::format("{} wagons",p.wagons));
			Button(335,249,34,"+",[]{if(proposal.wagons<20)++proposal.wagons;});
			Card(c,383,248,238,32,0xdde8db,8);
			Card(c,394,260,25,11,teal,2);
			Card(c,394,254,9,10,teal,2);
			Card(c,413,255,4,6,teal,1);
			double gap=std::min(32.,187./p.wagons);
			for(int i=0;i<p.wagons;++i) Card(c,424+i*gap,259,gap-2,12,0x9b5638,2);
			Title(196,339,200,"Total   "+Cash(p.price),16,teal);
			Button(408,320,213,"Choose stops  ›",[]{planning_stops=true;},true,39);
			return;
		}
		Title(196,110,425,GetString(STR_ENGINE_NAME,p.engine)+fmt::format("   ·   {} × ",p.wagons)+GetString(STR_ENGINE_NAME,p.wagon),14,teal);
		auto stops = Stops();
		if (stops.size() < 2) { Label(196,199,425,"Build two rail stations to start a scheduled service.",15); return; }
		p.from.station = Cycle(stops,p.from.station,0);
		p.to.station = Cycle(stops,p.to.station,0);
		if (p.from.station == p.to.station) p.to.station = Cycle(stops,p.from.station,1);
		p.from.tile = Station::Get(p.from.station)->xy;
		p.to.tile = Station::Get(p.to.station)->xy;
		Title(196,151,88,"From",13,teal);
		Title(196,195,88,"To",13,teal);
		Picker(286,135,335,GetPlannedStopName(p.from),stops,p.from.station);
		std::erase(stops,p.from.station);
		Picker(286,179,335,GetPlannedStopName(p.to),stops,p.to.station);
		Button(196,226,207,p.full_load?"Full load":"Load available",[]{proposal.full_load=!proposal.full_load;confirm_purchase=false;},p.full_load);
		Button(414,226,207,p.both_ways?"Both ways":"Outbound only",[]{proposal.both_ways=!proposal.both_ways;confirm_purchase=false;},p.both_ways);
		Title(196,283,425,"Cash   "+Cash(Company::Get(_local_company)->money)+"      Total   "+Cash(p.price),14,teal);
		Title(196,309,425,feedback.empty()?"Check the track connection before buying.":feedback,13);
		if (p.price <= GetAvailableMoney(_local_company) && !IsBuyingTrain()) {
			Button(196,332,425,(confirm_purchase ? "Buy and start   " : "Review purchase   ")+Cash(p.price),[]{
				if (!confirm_purchase) { confirm_purchase = true; return; }
				confirm_purchase = false;
				if (BuyPlannedTrain(proposal)) OpenDesk(Desk::Closed);
			},true,37);
		} else Label(196,351,425,IsBuyingTrain() ? "Purchase in progress" : "Insufficient funds",14,0xa9452b);
	}

	bool TrainSide(const Train *v,const char *title)
	{
		Sidebar("Train",0);
		constexpr Desk targets[]={Desk::Route,Desk::Rules,Desk::Times,Desk::Links};
		constexpr const char *titles[]={"Route","Orders","Timetable","Copy & share"};
		for(int j=0;j<4;++j){
			auto target=targets[j];
			Link(66+j*43,titles[j],desk==target,[target]{SwitchRoute(target);});
		}
		Link(266,"‹ Fleet",false,[]{OpenDesk(Desk::Fleet);});
		Title(196,31,171,title,21);
		Title(370,31,209,v?GetString(STR_VEHICLE_NAME,route_id):"Train unavailable",14,teal);
		if(!v) {Title(196,154,416,"This train is no longer available.");return false;}
		if(v->IsOrderListShared())Title(196,58,420,"Shared route   ·   Edits affect all linked trains",13,0xa9452b);
		return true;
	}

	void Route()
	{
		auto *v = OwnTrain(route_id);
		if (!TrainSide(v,"Route")) return;
		auto id=route_id;
		size_t n=v->GetNumOrders();
		order_index=n?std::min(order_index,n-1):0;
		if (!v->IsOrderListShared()) Title(196,58,420,"Select a stop to edit its orders or timetable.",13,teal);
		first_row=std::clamp(first_row,order_index>3?order_index-3:0,order_index);
		ListScroll(n,4,79,247,false);
		size_t start=first_row;
		for (size_t i = start; i < std::min(n,start+4); ++i) {
			auto *order = v->GetOrder(i);
			int y = 79+43*(i-start);
			std::string name = order->IsType(OT_GOTO_STATION) ? GetString(STR_STATION_NAME,order->GetDestination()) :
					order->IsType(OT_GOTO_DEPOT) ? "Depot" : order->IsType(OT_CONDITIONAL) ? fmt::format("Jump to order {}",order->GetConditionSkipToOrder()+1) : order->IsType(OT_GOTO_WAYPOINT) ? "Waypoint" : "Automatic stop";
			bool selected=i==order_index;
			Card(c,196,y,426,39,selected?teal:0xe7ecdf,9);
			Title(207,y+19,30,fmt::format("{}",i+1),14,selected?paper:teal);
			Title(236,y+19,205,name,14,selected?paper:ink);
			Title(450,y+19,160,fmt::format("Wait {}   ·   Travel {}",order->GetWaitTime(),order->GetTravelTime()),12,selected?paper:teal);
			controls.push_back({196,y,426,39,[i]{order_index=i;confirm_delete=false;}});
		}
		if (n) {
			auto i = order_index;
			for (int step : {-1,1}) {
				int target = int(i)+step;
				if (target >= 0 && size_t(target) < n) Button(step < 0 ? 196 : 266,256,64,step < 0 ? "Up" : "Down",[id,i,target]{
					auto *t = OwnTrain(id);
					if (t && Command<Commands::MoveOrder>::Post(STR_ERROR_CAN_T_MOVE_THIS_ORDER,t->tile,id,i,target)) order_index = target;
					confirm_delete = false;
				});
			}
			Button(338,256,162,confirm_delete ? "Confirm removal" : "Remove stop",[id,i,n]{
				if (!confirm_delete) { confirm_delete = true; return; }
				confirm_delete = false;
				auto *t = OwnTrain(id);
				if (t && t->GetNumOrders() == n && i < n) Command<Commands::DeleteOrder>::Post(STR_ERROR_CAN_T_DELETE_THIS_ORDER,t->tile,id,i);
			},confirm_delete);
		} else Title(196,165,420,"Add a station below to begin.",16);
		if(n && v->GetOrder(order_index)->IsType(OT_GOTO_STATION)) {
			Button(196,293,206,"Edit loading & stops",[]{SwitchRoute(Desk::Rules);});
			Button(413,293,208,"Adjust times",[]{SwitchRoute(Desk::Times);});
		} else Title(196,311,420,"ADD A STATION",12,teal);
		auto stations = Stops();
		if (stations.empty()) {Title(196,351,420,"Build a station to add a stop.");return;}
		add_stop = Cycle(stations,add_stop,0);
		Picker(196,332,281,GetString(STR_STATION_NAME,add_stop),stations,add_stop);
		Button(486,333,135,"Add stop",[id,stop=add_stop]{
			auto *t = OwnTrain(id);
			if (!t || !Station::IsValidID(stop)) return;
			Order order;
			order.MakeGoToStation(stop);
			order.SetNonStopType(OrderNonStopFlag::NonStop);
			order.SetStopLocation(_settings_client.gui.stop_location);
			auto index = t->GetNumOrders();
			if (Command<Commands::InsertOrder>::Post(STR_ERROR_CAN_T_INSERT_NEW_ORDER,t->tile,id,index,order)) order_index = index;
			confirm_delete = false;
		},true);
	}

	void Atlas()
	{
		Sidebar("Atlas",3);
		static constexpr const char *names[]={"Rail network","Services","Waiting cargo","Production"};
		for(int i=0;i<4;++i) Link(70+i*43,names[i],layer==i,[i]{layer=i;});
		Button(18,276,68,"Region",[]{regional=true;},regional);
		Button(92,276,68,"World",[]{regional=false;},!regional);
		Title(196,33,380,names[layer],22);
		Title(196,61,420,"Click the map to go there.",13,teal);
		float span = regional ? 42.f : float(std::max(Map::SizeX(),Map::SizeY()));
		float scale = (regional ? 408.f : 250.f)/span;
		float cx = regional ? _view3d.camera.target.x : Map::SizeX()/2.f;
		float cy = regional ? _view3d.camera.target.y : Map::SizeY()/2.f;
		auto point = [=](TileIndex t) -> CGPoint {return {409.+(TileX(t)+0.5-cx)*scale,207.+(TileY(t)+0.5-cy)*scale};};
		Card(c,196,78,426,258,0x183e39,8);
		CGContextSaveGState(c);
		CGContextClipToRect(c,CGRectMake(197,79,424,256));
		int step = std::max(1,int(1.f/scale));
		for (int y = std::max(0,int(cy-130/scale)); y < std::min(int(Map::MaxY()),int(cy+130/scale)+1); y += step) {
			for (int x = std::max(0,int(cx-214/scale)); x < std::min(int(Map::MaxX()),int(cx+214/scale)+1); x += step) {
				auto t = TileXY(x,y);
				if (!IsValidTile(t)) continue;
				auto p = point(t);
				auto type = GetTileType(t);
				if (type == TileType::Clear) continue;
				int rgb = type == TileType::Water ? 0x327993 : type == TileType::House ? 0x88816b :
						type == TileType::Trees ? 0x275443 : type == TileType::Industry ? 0x776453 : 0x38534b;
				ColourFor(c,rgb);
				CGContextFillRect(c,CGRectMake(p.x-scale/2,p.y-scale/2,step*scale+0.3,step*scale+0.3));
			}
		}
		auto line = [&](CGPoint a,CGPoint b,int rgb,double width) {
			ColourFor(c,rgb);
			CGContextSetLineWidth(c,width);
			CGContextMoveToPoint(c,a.x,a.y);
			CGContextAddLineToPoint(c,b.x,b.y);
			CGContextStrokePath(c);
		};
		if (regional) {
			for (int y = std::max(1,int(cy)-15); y <= std::min(int(Map::MaxY())-1,int(cy)+15); ++y) {
				for (int x = std::max(1,int(cx)-29); x <= std::min(int(Map::MaxX())-1,int(cx)+29); ++x) {
					TileIndex t = TileXY(x,y);
					if (!IsValidTile(t)) continue;
					auto tracks = TrackdirBitsToTrackBits(GetTileTrackStatus(t,TransportType::Rail,RoadTramType::Invalid).trackdirs);
					auto p = point(t);
					CGPoint ends[] = {{p.x-scale/2,p.y},{p.x+scale/2,p.y},{p.x,p.y-scale/2},{p.x,p.y+scale/2}};
					static constexpr int pairs[][2] = {{0,1},{2,3},{0,2},{1,3},{2,1},{0,3}};
					for (int i = 0; i < 6; ++i) if (tracks.Test(static_cast<Track>(i))) line(ends[pairs[i][0]],ends[pairs[i][1]],0xc8d7b7,2);
					if (IsTileType(t,TileType::TunnelBridge) && GetTunnelBridgeTransportType(t) == TransportType::Rail) {
						line(p,point(GetOtherTunnelBridgeEnd(t)),0x91bcba,2);
					}
				}
			}
		}
		auto dot = [&](CGPoint p, double size, int colour){
			ColourFor(c,colour);
			CGContextFillEllipseInRect(c,CGRectMake(p.x-size,p.y-size,2*size,2*size));
		};
		for (auto *t : Train::Iterate()) {
			if (!OwnTrain(t->index)) continue;
			if (layer == 1) {
				const Station *last = nullptr;
				for (auto &o : t->Orders()) {
					if (!o.IsType(OT_GOTO_STATION)) continue;
					auto *st = Station::GetIfValid(o.GetDestination().ToStationID());
					if (last && st) line(point(last->xy),point(st->xy),0x6fe3d3,3);
					last = st;
				}
			}
			dot(point(t->tile),3.7,0xf6a163);
		}
		if (layer == 3) {
			for (auto *ind : Industry::Iterate()) {
				uint made = 0;
				for (const auto &p : ind->produced) made += p.history[LAST_MONTH].production;
				dot(point(ind->location.tile),std::min(16.,2.+std::sqrt(double(made))*0.6),0xfaba65);
			}
		}
		for (auto *st : Station::Iterate()) {
			if (st->owner != _local_company || !st->IsInUse()) continue;
			uint waiting = 0;
			for (const auto &g : st->goods) waiting += g.TotalCount();
			auto p = point(st->xy);
			if (p.x < 197 || p.y < 79 || p.x > 621 || p.y > 335) continue;
			double size = layer == 2 ? std::min(16.,3.+std::sqrt(double(waiting))*0.6) : 4;
			dot(p,size+1,ink);
			dot(p,size,paper);
			if (regional && layer != 3) {
				auto text = layer == 2 ? fmt::format("{} waiting",waiting) : GetString(STR_STATION_NAME,st->index);
				int left=Clamp(int(p.x)-61,199,497);
				int top=p.y<104 ? int(p.y)+8 : int(p.y)-24;
				Card(c,left,top,122,17,ink,6);
				Label(left,top+8,122,text,11,paper);
			}
		}
		CGContextRestoreGState(c);
		Label(196,356,426,layer == 3 ? "Gold circles  ·  Output last month" : layer == 2 ? "White circles  ·  Cargo waiting at your stations" :
				layer == 1 ? "Turquoise lines  ·  Scheduled links between stops" : regional ? "Track in cream    ·    Trains in orange    ·    Stations in white" : "World overview    ·    Trains in orange    ·    Stations in white",13,teal);
		controls.push_back({196,78,426,258,[=]{
			int x = Clamp(int(cx+(desk_x-409)/scale),1,int(Map::MaxX())-1);
			int y = Clamp(int(cy+(desk_y-207)/scale),1,int(Map::MaxY())-1);
			OpenDesk(Desk::Closed);
			ScrollMainWindowToTile(TileXY(x,y),true);
		}});
	}

	void Field(int x,int y,int width,std::string hint)
	{
		Button(x,y,width,(input.empty()?hint:input)+(typing?"  ▏":""),[]{typing=true;},typing,34);
	}

	void CategorySettings()
	{
		auto groups=Categories();
		if(category>=int(groups.size()))category=-1;
		Title(196,33,380,category<0?"All settings":GetString(groups[category]->title),22);
		if (desk == Desk::Option) {
			auto *sd=editing;
			Button(196,62,107,"‹ Settings",[]{
				OpenDesk(Desk::Settings);
				first_row=option_page;
			});
			Title(314,77,307,std::string(sd->GetName()),12,teal);
			Title(196,118,425,SettingText(sd),16);
			std::string help=StrMakeValid(GetString(sd->GetHelp()),{});
			for (int i=0;i<5 && !help.empty();++i) {
				auto pos=help.size()>55?help.rfind(' ',55):std::string::npos;
				Title(196,151+i*19,425,help.substr(0,pos),13,0x516960);
				if(pos==std::string::npos) break;
				help.erase(0,pos+1);
			}
			if(!sd->IsEditable()){Title(196,281,425,"Locked for this game or network role");return;}
			if(!sd->IsBoolSetting() && !sd->flags.Test(SettingFlag::GuiDropdown)){
				auto [low,high]=sd->GetRange();
				Field(196,260,280,fmt::format("Value   {} – {}",low,high));
				Button(487,262,134,"Apply",[]{
					int64_t value=0;
					auto end=input.data()+input.size();
					auto r=std::from_chars(input.data(),end,value);
					if (r.ec!=std::errc{} || r.ptr!=end) { feedback="Enter a whole number"; return; }
					Adjust(editing,value);
					if(feedback.empty()){input.clear();typing=false;}
				},true);
				submit=controls.back().action;
			} else StepSetting(sd,196,262,425);
			Button(196,332,151,"Restore default",[sd]{Adjust(sd,sd->GetDefaultValue());});
			Title(359,347,262,feedback,13,teal);
			return;
		}
		bool sound=category>=0 && groups[category]->title==STR_CONFIG_SETTING_SOUND;
		if(sound) {
			for(int i=0;i<2;++i){
				int y=60+i*39;
				auto &vol=i?_settings_client.music.music_vol:_settings_client.music.effect_vol;
				Title(198,y+15,151,i?"Music":"Sound effects");
				Label(390,y+15,100,fmt::format("{}%",int(vol)*100/127),15,teal);
				for (int step:{-1,1}) Button(step<0?348:492,y,38,step<0?"−":"+",[&vol,i,step]{
					vol=Clamp(int(vol)+step*8,0,127);
					if (i) MusicDriver::GetInstance()->SetVolume(vol); else SetEffectVolume(vol);
				});
				Button(540,y,81,"Mute",[&vol,i]{vol=0;if (i) MusicDriver::GetInstance()->SetVolume(0); else SetEffectVolume(0);},vol==0);
			}
			Card(c,197,139,423,1,0xd7ddcf,0);
		}
		std::vector<const IntSettingDesc*> list;
		if(category<0)ListOptions(GetSettingsTree(),list);else ListOptions(*groups[category],list);
		size_t per_page=sound?4:7;
		ListScroll(list.size(),int(per_page),sound?154:61);
		for(size_t i=first_row;i<std::min(first_row+per_page,list.size());++i){
			auto *sd=list[i];
			int y=(sound?154:61)+(sound?45:39)*(i-first_row);
			Button(196,y,327,SettingText(sd),[sd]{
				editing=sd;
				option_page=first_row;
				OpenDesk(Desk::Option);
			},false,34);
			StepSetting(sd,529,y,92);
		}
	}

	void StepSetting(const IntSettingDesc *sd,int x,int y,int width)
	{
		int v=ReadOption(sd);
		if (!sd->IsEditable()) Label(x,y+17,width,"Locked",13,teal);
		else if(sd->IsBoolSetting()) Button(x,y,width,v?"On":"Off",[sd,v]{Adjust(sd,!v);},v,34);
		else for(int step:{-1,1}){
			auto [low,high]=sd->GetRange();
			bool zero=sd->flags.Test(SettingFlag::GuiZeroIsSpecial);
			int64_t next=int64_t(v)+step*std::max(1,sd->interval);
			if(step>0 && v==0 && zero)next=low;
			if(step<0 && v==low && zero)next=0;
			else next=std::clamp<int64_t>(next,low,high);
			Button(step<0?x:x+width/2+2,y,width/2-2,step<0?"−":"+",[sd,next]{Adjust(sd,next);},next!=v,34);
		}
	}

	void Orders()
	{
		auto *v=OwnTrain(route_id);
		auto id=route_id;
		bool times=desk==Desk::Times;
		if (!TrainSide(v,times?"Timetable":"Orders")) return;
		size_t n=v->GetNumOrders();
		if (order_index>=n) order_index=0;
		auto i=order_index;
		auto *o=n?v->GetOrder(i):nullptr;
		Button(196,76,37,"‹",[n]{if (n) order_index=(order_index+n-1)%n;});
		Button(585,76,37,"›",[n]{if (n) order_index=(order_index+1)%n;});
		std::string name=!o?"No orders":o->IsType(OT_GOTO_STATION)?GetString(STR_STATION_NAME,o->GetDestination()):
			o->IsType(OT_GOTO_DEPOT)?"Depot":o->IsType(OT_CONDITIONAL)?"Conditional jump":o->IsType(OT_GOTO_WAYPOINT)?"Waypoint":"Automatic stop";
		Label(235,91,348,fmt::format("{} / {}   {}",n?i+1:0,n,name),14,teal);
		if(!v->IsOrderListShared())Title(196,57,425,times?"Times are in ticks. Changes apply immediately.":"Use the arrows to switch stops. Edits apply immediately.",13,teal);
		if (times) {
			if (!o) {Title(196,176,424,"Add a stop on the Route tab to set times.");return;}
			for (int k=0;k<3;++k) {
				int y=133+k*53;
				auto field=k==0?MTF_WAIT_TIME:k==1?MTF_TRAVEL_TIME:MTF_TRAVEL_SPEED;
				int value=k==0?o->GetWaitTime():k==1?o->GetTravelTime():o->GetMaxSpeed();
				Title(196,y+5,150,k==0?"Wait time":k==1?"Travel time":"Speed limit");
				Title(196,y+23,152,k==2?(value==65535?"Unlimited":GetString(STR_PURCHASE_INFO_SPEED,PackVelocity(value,VehicleType::Train))):fmt::format("{} tick{}",value,value==1?"":"s"),14,teal);
				if ((k==0 && (!o->IsType(OT_GOTO_STATION)||o->GetNonStopType().Test(OrderNonStopFlag::GoVia))) || o->IsType(OT_CONDITIONAL) || o->IsType(OT_IMPLICIT)) continue;
				for (int j=0;j<5;++j) {
					int delta[]={-10,-1,1,10,0};
					int next=j==4?(k==2?65535:0):Clamp((value==65535 && k==2?v->GetDisplayMaxSpeed():value)+delta[j],k==2?1:0,65534);
					Button(357+j*54,y,49,j==4?"Reset":fmt::format("{:+}",delta[j]),[id,i,field,next]{
						if (OwnTrain(id)) Command<Commands::ChangeTimetable>::Post(STR_ERROR_CAN_T_TIMETABLE_VEHICLE,id,i,field,next);
					});
				}
			}
			bool fill=v->vehicle_flags.Test(VehicleFlag::AutofillTimetable);
			Button(196,299,227,fill?"Stop learning":"Learn times on next circuit",[id,fill]{
				if (OwnTrain(id)) Command<Commands::AutofillTimetable>::Post(STR_ERROR_CAN_T_TIMETABLE_VEHICLE,id,!fill,false);
			},fill);
			Button(434,299,188,"Reset lateness",[id]{if (OwnTrain(id)) Command<Commands::SetVehicleOnTime>::Post(STR_ERROR_CAN_T_TIMETABLE_VEHICLE,id,false);});
			Title(196,356,425,fmt::format("Schedule deviation   {} ticks",v->lateness_counter),13,teal);
			return;
		}
		auto change=[id,i](ModifyOrderFlags field,int value){
			if (auto *t=OwnTrain(id); t && i<t->GetNumOrders()) Command<Commands::ModifyOrder>::Post(STR_ERROR_CAN_T_MODIFY_THIS_ORDER,t->tile,id,i,field,value);
		};
		if (o && o->IsType(OT_GOTO_STATION)) {
			auto flags=o->GetNonStopType();
			bool via=flags.Test(OrderNonStopFlag::GoVia);
			bool direct=flags.Test(OrderNonStopFlag::NonStop);
			Button(196,128,138,direct?"Non-stop":"Allow intermediate",[change,flags]() mutable {change(MOF_NON_STOP,flags.Flip(OrderNonStopFlag::NonStop).base());},direct);
			Button(339,128,138,via?"Pass through":"Stop here",[change,flags]() mutable {change(MOF_NON_STOP,flags.Flip(OrderNonStopFlag::GoVia).base());},via);
			if (!via) {
				int at=to_underlying(o->GetStopLocation());
				const char *positions[]={"Near end","Middle","Far end"};
				Button(482,128,140,positions[at%3],[change,at]{change(MOF_STOP_LOCATION,(at+1)%3);});
				const char *loads[]={"Load available","Full load all","Full load any","No loading"};
				const char *unloads[]={"Unload accepted","Unload all","Transfer","No unloading"};
				int load[]={0,2,3,4},unload[]={0,1,2,4};
				for (int j=0;j<4;++j) {
					bool l=to_underlying(o->GetLoadType())==load[j],u=to_underlying(o->GetUnloadType())==unload[j];
					Button(196+j*108,170,102,loads[j],[change,l,val=load[j]]{if (!l) change(MOF_LOAD,val);},l);
					Button(196+j*108,210,102,unloads[j],[change,u,val=unload[j]]{if (!u) change(MOF_UNLOAD,val);},u);
				}
			}
		} else if (o && o->IsType(OT_GOTO_DEPOT)) {
			const char *labels[]={"Always visit","Service if due","Stop in depot","Unbunch"};
			int active=o->GetDepotActionType().Test(OrderDepotActionFlag::Unbunch)?3:o->GetDepotActionType().Test(OrderDepotActionFlag::Halt)?2:o->GetDepotOrderType().Test(OrderDepotTypeFlag::Service)?1:0;
			for (int j=0;j<4;++j) Button(196+j*108,161,102,labels[j],[change,j,active]{if (j!=active) change(MOF_DEPOT_ACTION,j);},j==active);
		} else if (o && o->IsType(OT_CONDITIONAL)) {
			const char *vars[]={"Load %","Reliability %","Max speed","Age","Needs service","Always","Life remaining","Max reliability","Reversing"};
			const char *checks[]={"=","≠","<","≤",">","≥","True","False"};
			int var=to_underlying(o->GetConditionVariable()),cmp=to_underlying(o->GetConditionComparator()),val=o->GetConditionValue();
			Button(196,130,238,vars[var],[change,var]{change(MOF_COND_VARIABLE,(var+1)%9);});
			if (var!=5) Button(447,130,175,checks[cmp],[change,cmp]{change(MOF_COND_COMPARATOR,cmp>=6?6+(cmp==6):(cmp+1)%6);});
			if (cmp<6 && var!=5) {
				Label(196,184,100,fmt::format("{}",val));
				for (int step:{-10,-1,1,10}) Button(307+(step==-10?0:step==-1?80:step==1?160:240),169,75,fmt::format("{:+}",step),[change,val,step]{change(MOF_COND_VALUE,Clamp(val+step,0,2047));});
			}
			int dest=o->GetConditionSkipToOrder();
			Button(196,210,426,fmt::format("Jump to order {}   ›",dest+1),[change,dest,n,i]{auto target=(dest+1)%n; change(MOF_COND_DESTINATION,target==i?(target+1)%n:target);});
		}
		if (n>1 && i!=v->cur_implicit_order_index) Button(196,260,184,"Skip to selected order",[id,i]{if (auto *t=OwnTrain(id)) Command<Commands::SkipToOrder>::Post(STR_ERROR_CAN_T_SKIP_TO_ORDER,t->tile,id,i);});
		if (n) Button(388,260,234,"Append jump to selected order",[id,i]{
			if (auto *t=OwnTrain(id); t && i<t->GetNumOrders()) {
				Order jump; jump.MakeConditional(i);
				auto pos=t->GetNumOrders();
				if (Command<Commands::InsertOrder>::Post(STR_ERROR_CAN_T_INSERT_NEW_ORDER,t->tile,id,pos,jump)) order_index=pos;
			}
		});
		std::vector<DepotID> depots;
		for (auto *d:Depot::Iterate()) if (IsRailDepotTile(d->xy) && IsTileOwner(d->xy,_local_company)) depots.push_back(d->index);
		if (!depots.empty()) {
			Title(196,309,420,"ADD A DEPOT VISIT",12,teal);
			order_depot=Cycle(depots,order_depot,0);
			Picker(196,325,273,GetString(STR_DEPOT_NAME,VehicleType::Train,order_depot),depots,order_depot);
			Button(478,326,144,"Append depot",[id,d=order_depot]{
				if (auto *t=OwnTrain(id); t && Depot::IsValidID(d)) {
					Order order; order.MakeGoToDepot(d,OrderDepotTypeFlag::PartOfOrders);
					auto pos=t->GetNumOrders();
					if (Command<Commands::InsertOrder>::Post(STR_ERROR_CAN_T_INSERT_NEW_ORDER,t->tile,id,pos,order)) order_index=pos;
				}
			},true);
		}
	}

	void SavedGames()
	{
		bool scenarios=browser_type==AbstractFileType::Scenario;
		bool heights=browser_type==AbstractFileType::Heightmap;
		bool folder=desk==Desk::Folder;
		bool info=desk==Desk::FileInfo || desk==Desk::Rename;
		Sidebar("Files",5);
		Link(59,"Browse",desk==Desk::Saves,[]{Files(SaveLoadOperation::Load,browser_type);});
		if (!FrontPage()) {
			Link(100,"Save as…",desk==Desk::Name,[]{NameFile(false);});
			Link(141,"Save new copy",false,[]{SaveCopy(CopyName());});
		} else {
			Link(100,"Refresh",false,[]{Files(SaveLoadOperation::Load,browser_type);});
		}
		if(!heights && !scenarios) Link(182,"New folder",folder,[]{NameFile(true);});
		Link(223,"Home folder",false,[heights,scenarios]{
			FiosItem home{};
			home.type=FIOS_TYPE_DIRECT;
			home.name=FioFindDirectory(heights?Subdirectory::Heightmap:scenarios?Subdirectory::Scenario:Subdirectory::Save);
			FiosBrowseTo(&home);
			Files(SaveLoadOperation::Load,browser_type);
		});
		if(!FrontPage())Link(281,"‹ Game menu",false,[]{OpenDesk(Desk::Menu);});
		Title(196,30,382,heights?"Heightmaps":scenarios?"Scenarios":folder?"New folder":desk==Desk::Name?"Save as":
				desk==Desk::Rename?"Rename save":info?"Save details":"Saved games",21);
		Title(196,56,425,feedback.empty()?FiosGetCurrentPath():feedback,13,feedback.empty()?teal:0x9b4932);
		if(info) {
			Card(c,196,94,425,90,0xe7ecdf,10);
			Title(210,119,397,chosen_file.title.GetDecodedString(),17);
			Title(210,155,397,file_info,13,teal);
			if(scenarios)return;
			if(desk==Desk::Rename){
				Field(196,216,286,"New name");
				Button(492,218,129,"Rename",submit,true);
			} else {
				Button(196,218,204,"Rename…",[]{OpenDesk(Desk::Rename);typing=true;submit=[]{MoveSave(false);};});
				Button(413,218,208,archive_confirm?"Confirm archive":"Archive",[]{MoveSave(true);},archive_confirm);
			}
			Title(196,290,425,"Archived games remain playable in the Archive folder.",13,teal);
			Button(196,332,151,"‹ Back to files",[]{Files(SaveLoadOperation::Load,browser_type);});
			return;
		}
		if(desk!=Desk::Saves){
			Title(196,123,425,folder?"Folder name":"Save name",15);
			Field(196,151,425,"Type a name");
			Button(196,210,153,"Cancel",[]{Files(SaveLoadOperation::Load);});
			Button(363,210,258,folder?"Create folder":"Save game",submit,true);
			Title(196,283,425,folder?"Press Enter to create the folder.":"The .sav extension is added automatically.",13,teal);
			Title(196,308,425,"Existing files are protected from overwriting.",13,teal);
			return;
		}
		Field(196,72,343,"Search files and folders");
		changed=[]{first_row=0;selection_to_load.reset();};
		Button(546,74,75,"×",[]{StopInput();first_row=0;selection_to_load.reset();feedback.clear();});
		std::vector<size_t> visible;
		for(size_t i=0;i<saves.size();++i){
			if(input.empty() || StrContainsIgnoreCase(saves[i].title.GetDecodedString(),input) ||
					StrContainsIgnoreCase(saves[i].name.substr(saves[i].name.rfind('/')+1),input))visible.push_back(i);
		}
		ListScroll(visible.size(),5,111);
		for(size_t j=first_row;j<std::min(first_row+5,visible.size());++j){
			size_t i=visible[j];
			int y=111+45*(j-first_row);
			auto &file=saves[i];
			if(heights && BrowserFile(file.type.detailed)){
				Button(196,y,425,file.title.GetDecodedString()+"    ›",[i]{
					_file_to_saveload.Set(saves[i]);
					OpenDesk(Desk::Closed);
					ShowHeightmapLoad();
				},false,40);
				continue;
			}
			if(!BrowserFile(file.type.detailed)){
				Button(196,y,425,file.type.detailed==DetailedFileType::FiosParent?"↑   Parent folder":"Folder    /    "+file.name+"   ›",[i]{
					if(FiosBrowseTo(&saves[i]))Files(SaveLoadOperation::Load,browser_type);
				},false,40);
				continue;
			}
			Card(c,196,y,425,40,0xeff0e3,8);
			Title(205,y+13,283,file.title.GetDecodedString(),14);
			std::time_t stamp=file.mtime/1000; // FiosItem stores milliseconds on macOS.
			char date[32]{};
			if(auto *local=std::localtime(&stamp);stamp && local)std::strftime(date,sizeof(date),"%d %b %Y   %H:%M",local);
			Title(205,y+29,285,std::string(date)+"    ·    Details  ›",12,teal);
			controls.push_back({196,y,299,40,[i]{ReviewFile(i);}});
			if(_networking){Label(498,y+20,119,"Online game",12);continue;}
			Button(498,y+5,116,selection_to_load==i?"Confirm load":"Load",[i]{
				if(selection_to_load!=i && !FrontPage()){
					selection_to_load=i;
					feedback="Loading replaces unsaved progress. Confirm to proceed.";
					return;
				}
				selection_to_load.reset();
				if (i>=saves.size() || _networking || FindWindowById(WindowClass::SaveLoad,0)) return;
				feedback=LoadChecked(saves[i]);
			},selection_to_load==i);
		}
	}

	void Statement()
	{
		Sidebar("Accounts",1);
		Title(196,32,360,"Income & expenses",21);
		Button(18,62,135,"‹ Finances",[]{OpenDesk(Desk::Economy);});
		const char *labels[]={"Construction","New vehicles","Train running","Road running","Aircraft running","Ship running","Property","Train income","Road income","Aircraft income","Ship income","Loan interest","Other"};
		auto &years=Company::Get(_local_company)->yearly_expenses;
		for (int k=0;k<3;++k) {
			int x=184+k*149;
			Label(x,78,144,k==0?"Current year":k==1?"Last year":"Two years ago",13,teal);
			Money total=0;
			for (int j=0;j<13;++j) {
				Money net=-years[k][static_cast<ExpensesType>(j)];
				total+=net;
				if (!k) Title(22,104+17*j,145,labels[j],13,paper);
				Label(x,104+17*j,144,Cash(net),12,net<0?0x9b5638:ink);
			}
			Card(c,x,340,143,31,0xdde8db,8);
			Label(x,355,143,"Net  "+Cash(total),14,teal);
		}

	}

	void Detail()
	{
		Summary card;
		if (!Describe(card,detail_type,detail_id)) { Header("Details","No longer available"); return; }
		Sidebar("Details",1);
		Title(196,33,368,card.title,19);
		Link(62,"‹ Inspect",false,[]{OpenDesk(Desk::Closed); Inspect(detail_type,detail_id);});
		Title(196,69,425,card.status,14,teal);
		for (int k=0;k<3;++k) {
			Card(c,196+k*144,104,137,62,0xe7ecdf,9);
			Label(196+k*144,122,137,card.rows[k].first,12);
			Label(196+k*144,149,137,card.rows[k].second,15,teal);
		}
		std::vector<std::pair<std::string,std::string>> lines;
		if (detail_type==Item::Rail) {
			auto *t=Train::Get(VehicleID{detail_id});
			for (auto *u=t;u;u=u->Next()) lines.emplace_back(GetString(STR_ENGINE_NAME,u->engine_type),u->cargo_cap?fmt::format("{}    {} / {}",GetString(CargoSpec::Get(u->cargo_type)->name),u->cargo.StoredCount(),u->cargo_cap):"Locomotive");
		} else if (detail_type==Item::Station) {
			auto *st=Station::Get(StationID(detail_id));
			for (auto *cargo:_sorted_cargo_specs) {
				auto &g=st->goods[cargo->Index()];
				if (g.TotalCount() || g.HasRating()) lines.emplace_back(GetString(cargo->name),fmt::format("{} waiting   ·   {}% rating",g.TotalCount(),g.rating*100/255));
			}
		} else if (detail_type==Item::Town) {
			auto *town=Town::Get(TownID(detail_id));
			for (auto *st:Station::Iterate()) if (st->town==town && st->IsInUse()) lines.emplace_back(GetString(STR_STATION_NAME,st->index),st->owner==_local_company?"Your station":"Other station");
		} else {
			auto *ind=Industry::Get(IndustryID(detail_id));
			for (auto &p:ind->produced) if (IsValidCargoType(p.cargo)) lines.emplace_back(GetString(CargoSpec::Get(p.cargo)->name),fmt::format("{} made   ·   {} shipped",p.history[LAST_MONTH].production,p.history[LAST_MONTH].transported));
			for (auto &a:ind->accepted) if (IsValidCargoType(a.cargo)) lines.emplace_back(GetString(CargoSpec::Get(a.cargo)->name),"Accepted");
		}
		ListScroll(lines.size(),5,175,325);
		for (size_t i=first_row;i<std::min(lines.size(),first_row+5);++i) {
			int y=189+30*(i-first_row);
			Title(196,y,194,lines[i].first,13);
			Title(401,y,220,lines[i].second,13,teal);
		}
	}

	void Leave()
	{
		Sidebar("Exit",0);
		Link(70,"‹ Game menu",false,[]{OpenDesk(Desk::Menu);});
		Link(121,"Main menu",!quitting,[]{AskExitToGameMenu();});
		Link(164,"Quit Diorama",quitting,[]{AskExitGame();});
		Title(196,33,383,quitting?"Quit Diorama?":"Return to the main menu?",21);
		Title(196,85,425,StrMakeValid(GetString(STR_COMPANY_NAME,_local_company),{}),17);
		Title(196,111,425,GetString(STR_JUST_DATE_LONG,TimerGameCalendar::date),14,teal);
		Title(196,151,425,"Save a new copy in your save folder before leaving.",14);
		Button(196,174,425,quitting?"Save and quit":"Save and return to main menu",[]{FinishExit(true);},true,40);
		Button(196,225,425,"Keep playing",[]{OpenDesk(Desk::Closed);},false,38);
		if (!feedback.empty()) Title(196,284,425,feedback,13,0x973e24);
		else Title(196,284,425,"Leaving without saving discards your latest changes.",13,0x973e24);
		Card(c,196,299,425,34,0xf5e4d7,8);
		Label(196,316,425,quitting?"Quit without saving":"Return to main menu without saving",14,0x973e24);
		controls.push_back({196,299,425,34,[]{FinishExit(false);}});
	}

	void Article()
	{
		Sidebar("News",1);
		Title(196,33,370,article_date,18);
		Link(73,"‹ Inbox",false,[]{OpenDesk(Desk::Closed); Inspect(Item::News,0);});
		std::string line=article_text;
		for (int k=0;k<11 && !line.empty();++k) {
			auto end=line.size()>52 && k!=10?line.rfind(' ',52):std::string::npos;
			Title(196,84+k*21,425,line.substr(0,end),14);
			if (end==std::string::npos) break;
			line.erase(0,end+1);
		}
		for (size_t i=0;i<locations.size();++i) Button(196+i*217,326,208,i?"Second location":"View location",[tile=locations[i]]{
			OpenDesk(Desk::Closed);
			if (IsValidTile(tile)) ScrollMainWindowToTile(tile,true);
		},true);
	}

	void Links()
	{
		auto *v=OwnTrain(route_id);
		if (!TrainSide(v,"Copy & share")) return;
		std::vector<VehicleID> choices;
		for (auto *t:Train::Iterate()) if (t!=v && OwnTrain(t->index)) choices.push_back(t->index);
		if (choices.empty()) { Label(196,184,425,"A second train is needed to copy or share orders."); return; }
		order_source=Cycle(choices,order_source,0);
		Label(196,118,425,"Use the orders from",14,teal);
		Picker(196,141,425,GetString(STR_VEHICLE_NAME,order_source),choices,order_source);
		Label(196,202,425,"A copy is independent. Shared orders update all linked trains.");
		Label(196,232,425,clone_choice<0?"Both replace the selected train’s current route.":"Press the highlighted button again to replace this route.",14,teal);
		for (int j=0;j<2;++j) Button(196+j*218,264,207,j?"Share orders":"Copy orders",[j,id=route_id,source=order_source]{
			if (clone_choice!=j) { clone_choice=j; return; }
			auto *t=OwnTrain(id);
			if (!t || !OwnTrain(source)) return;
			if (Command<Commands::CloneOrder>::Post(j?STR_ERROR_CAN_T_SHARE_ORDER_LIST:STR_ERROR_CAN_T_COPY_ORDER_LIST,t->tile,j?CO_SHARE:CO_COPY,id,source)) OpenDesk(Desk::Route);
			clone_choice=-1;
		},clone_choice==j);
		if (v->IsOrderListShared()) Button(196,322,425,"Stop sharing and keep a copy",[id=route_id]{
			auto *t=OwnTrain(id);
			if (!t || !t->IsOrderListShared()) return;
			auto *other=t->FirstShared()==t?t->NextShared():t->FirstShared();
			if (other && Command<Commands::CloneOrder>::Post(STR_ERROR_CAN_T_STOP_SHARING_ORDER_LIST,t->tile,CO_COPY,id,other->index)) OpenDesk(Desk::Route);
		});
	}

	void Scores()
	{
		Sidebar("Scores",1);
		Title(196,33,380,"Top companies",21);
		const auto &scores=_highscore_table[SP_CUSTOM];
		for (size_t i=0;i<scores.size();++i) {
			auto &entry=scores[i];
			int y=66+int(i)*50;
			Card(c,196,y,426,43,0xe7ecdf,10);
			Label(198,y+21,39,fmt::format("{}",i+1),17,teal);
			Label(239,y+21,180,entry.name.empty()?"—":entry.name);
			if (!entry.name.empty()) Label(421,y+21,197,GetString(STR_HIGHSCORE_STATS,entry.title,entry.score),13,teal);
		}
	}

	void NewGame()
	{
		auto &g=_settings_newgame.game_creation;
		Sidebar("New game",0);
		Title(196,33,365,"Landscape & starting date",21);
		const char *climates[]={"Temperate","Arctic","Tropical","Toyland"};
		for (int k=0;k<4;++k) Button(196+k*108,72,101,climates[k],[k]{SetNewLandscapeType(static_cast<LandscapeType>(k));},k==to_underlying(g.landscape),42);
		Label(196,144,205,"Map width",14,teal);
		Label(417,144,205,"Map height",14,teal);
		for (int k=0;k<2;++k) {
			int x=196+221*k;
			Label(x+45,185,115,fmt::format("{} tiles",1U<<(k?g.map_y:g.map_x)),16);
			for (int step:{-1,1}) Button(x+(step<0?0:162),169,43,step<0?"−":"+",[k,step]{
				auto &settings=_settings_newgame.game_creation;
				auto &bits=k?settings.map_y:settings.map_x;
				bits=Clamp(int(bits)+step,int(MIN_MAP_SIZE_BITS),int(MAX_MAP_SIZE_BITS));
			});
		}
		Label(196,227,425,"Starting date",14,teal);
		Label(302,268,214,GetString(STR_JUST_DATE_LONG,TimerGameCalendar::ConvertYMDToDate(g.starting_year,0,1)),16);
		for (int step:{-10,-1,1,10}) Button(step==-10?196:step==-1?250:step==1?519:573,253,48,fmt::format("{:+}",step),[step]{
			auto &year=_settings_newgame.game_creation.starting_year;
			year=Clamp(year+step,CalendarTime::MIN_YEAR,CalendarTime::MAX_YEAR);
		});
		Button(196,322,200,"Full generator…",[]{OpenDesk(Desk::Closed); ShowGenerateLandscape();});
		Button(407,322,215,"Generate world",[]{OpenDesk(Desk::Closed); StartNewGameWithoutGUI(GENERATE_NEW_SEED);},true);
	}

	void Title(int x,int y,int width,std::string text,int size=14,int colour=ink)
	{
		ColourFor(c,colour);
		Text(c,x,y,StrMakeValid(text,{}),size,width,true);
	}

	void Sidebar(const char *title, int symbol)
	{
		Card(c,4,4,171,HEIGHT-9,ink,15);
		ColourFor(c,ink);
		CGContextFillRect(c,CGRectMake(144,4,31,HEIGHT-9));
		ColourFor(c,0xffcc80);
		CGContextSaveGState(c);
		CGContextTranslateCTM(c,0,13);
		Icon(c,symbol,37);
		CGContextRestoreGState(c);
		Title(59,38,103,title,21,paper);
		Button(17,340,145,FrontPage()?"Main menu":"Back to map",[]{OpenDesk(Desk::Closed);},true,33);
		Button(592,18,32,"×",[]{OpenDesk(Desk::Closed);});
	}

	void Link(int y,std::string label,bool active,std::function<void()> action)
	{
		if (active) Card(c,15,y,149,39,paper,9);
		Title(29,y+19,124,label,14,active?ink:paper);
		controls.push_back({15,y,149,39,std::move(action)});
	}

	void Menu()
	{
		constexpr int muted=0x516960;
		Sidebar(FrontPage()?"Options":"Diorama",0);
		auto groups=Categories();
		struct Entry { Desk page; int group; std::string name; };
		std::vector<Entry> entries;
		if (!FrontPage()) {
			entries={{Desk::Menu,-1,"Game"},{Desk::Keymap,-1,"Controls"},{Desk::Display,-1,"Camera"},{Desk::Scene,-1,"Scenery"}};
		}
		for (int i=0;i<int(groups.size());++i) {
			Entry entry{Desk::Settings,i,GetString(groups[i]->title)};
			if (!FrontPage() && groups[i]->title==STR_CONFIG_SETTING_SOUND) entries.insert(entries.begin()+3,entry);
			else entries.push_back(entry);
		}
		auto bar=MenuBar(int(entries.size()));
		for(int j=menu_top;j<std::min(int(entries.size()),menu_top+menu_rows);++j){
			const auto &entry=entries[j];
			int y=bar.top+(j-menu_top)*29;
			bool active=entry.page==Desk::Settings ? (desk==Desk::Settings || desk==Desk::Option) &&
					category==entry.group : desk==entry.page;
			if(active) Card(c,13,y,136,27,paper,8);
			Title(22,y+14,122,entry.name,14,active?ink:paper);
			controls.push_back({13,y,136,28,[target=entry.page,index=entry.group]{
				int top=menu_top;
				OpenDesk(target);
				menu_top=top;
				if(target==Desk::Settings)category=index;
			}});
		}
		bar.Draw(c,menu_top,true);
		if(FrontPage()) Button(17,296,145,"System options",[]{OpenDesk(Desk::Closed);ShowGameOptions();});
		else {
			Button(17,296,31,"−",[]{ChangeFont(font_percent-5);});
			Label(48,310,82,fmt::format("Text {}%",font_percent),13,paper);
			Button(131,296,31,"+",[]{ChangeFont(font_percent+5);});
		}
		if (desk == Desk::Settings || desk == Desk::Option) { CategorySettings(); return; }
		auto heading=[&](const char *name,const std::string &sub) {
			Title(196,33,386,name,22);
			Title(197,60,428,sub,13,muted);
		};
		auto toggle=[&](int y,const char *title,bool &flag) {
			Title(199,y+14,280,title);
			Button(531,y,91,flag?"On":"Off",[&flag]{flag=!flag;SavePreferences();},flag,28);
		};
		if (desk==Desk::Keymap) {
			heading("Controls",capture<0?"Select a key to change it. Assigned keys swap places.":
					fmt::format("Press a key for {}   ·   Esc cancels",action_names[capture]));
			for (int i=0;i<int(bindings.size());++i) {
				int x=196+220*(i%2), y=81+38*(i/2);
				Title(x,y+15,123,action_names[i],13);
				Button(x+125,y,80,capture==i?"Press…":KeyName(bindings[i]),[i]{
					ReleaseMovement(); capture=i; feedback.clear();
				},capture==i);
			}
			Card(c,197,269,423,1,0xd7ddcf,0);
			Title(198,288,425,feedback.empty()?(capture==boost?"Shift or any unused key": "Letters, numbers, arrows or Space"):feedback,13,muted);
#ifdef __ANDROID__
			Title(198,311,425,"Drag to pan. Pinch to zoom. Twist to rotate. Slide two fingers to tilt.",12,muted);
#else
			Title(198,311,425,"Middle drag rotates and tilts. Right drag pans. Scroll to zoom.",12,muted);
#endif
			Button(196,337,204,movement_enabled?"Movement on":"Movement off",[]{
				StopInput(); movement_enabled=!movement_enabled; feedback.clear(); SavePreferences();
			},movement_enabled,34);
			Button(416,337,205,"Restore default keys",[]{
				StopInput(); bindings=defaults; movement_enabled=true; feedback="Default keys restored"; SavePreferences();
			},false,34);
		} else if (desk==Desk::Display) {
#ifdef __ANDROID__
			heading("Camera & graphics","Adjust the lens and the level of landscape detail.");
#else
			heading("Camera & window","The lens changes how much of the landscape you can see.");
#endif
			auto &cam=_view3d.camera;
			int angle=int(std::round(std::atan(cam.HalfHeight())*(360.f/3.14159265f)));
			Title(197,99,300,"Vertical field of view",15);
			Title(551,98,70,fmt::format("{}°",angle),21,teal);
			auto lens=[](int value){_view3d.camera.vertical_fov=value; SavePreferences();};
			Button(196,126,78,"− 5°",[=]{lens(std::max(20,angle-5));});
			Button(281,126,78,"+ 5°",[=]{lens(std::min(75,angle+5));});
			Button(370,126,115,"Automatic",[=]{lens(0);},!cam.vertical_fov);
			Button(495,126,126,"Face north",[]{OpenDesk(Desk::Closed);View3DTurnNorth();});
			Card(c,197,181,423,1,0xd7ddcf,0);
#ifdef __ANDROID__
			Title(197,207,420,"Graphics quality",15);
			Button(196,231,206,"Balanced",[]{high_detail=false; SavePreferences();},!high_detail);
			Button(415,231,206,"High",[]{high_detail=true; SavePreferences();},high_detail);
			Title(197,290,425,high_detail?"Longer detail range, reflections and lens effects.":"Shorter detail range and fewer effects to reduce GPU load.",13,muted);
			Title(197,318,425,"Pinch to zoom, twist to rotate and slide two fingers to tilt.",13,muted);
#else
			Title(197,207,220,"Window size",15);
			if (!_fullscreen) Label(448,207,173,fmt::format("{} × {} pt",_cur_resolution.width,_cur_resolution.height),14,teal);
			if (!_fullscreen) {
				for(int i=0;i<3;i++){
					int w=i==0?900:i==1?1280:1600, h=i==0?600:i==1?720:900;
					Button(196+i*145,231,135,fmt::format("{} × {}",w,h),[w,h]{ChangeResInGame(w,h);},int(_cur_resolution.width)==w && int(_cur_resolution.height)==h);
				}
			} else Title(197,245,420,"Exit full screen to change the window size.",13,muted);
			Title(197,290,425,"Drag any window edge or corner for a custom size.",13,muted);
			Title(197,310,425,"Your window size and lens are saved on this Mac.",13,muted);
			Button(196,337,425,_fullscreen?"Exit full screen":"Enter full screen",[]{ToggleFullScreen(!_fullscreen);},true,34);
#endif
		} else if (desk==Desk::Scene) {
			heading("Scenery","Automatic follows the game. Your choices only change the view.");
			auto selector = [&]<typename T>(int y, const char *title, T &choice, std::initializer_list<const char *> names) {
				Title(197,y,420,title,15);
				int x = 196;
				int i = 0;
				for (const char *name : names) {
					const auto value = static_cast<T>(i);
					int width = i == 0 ? 93 : 328 / (int(names.size())-1) - 4;
					Button(x,y+15,width,name,[&choice,value] {
						choice = value;
						SavePreferences();
					},choice == value,34);
					x += width + 4;
					++i;
				}
			};
			auto &scene = _view3d.scenery;
			selector(91,"Season",scene.season,{"Automatic","Spring","Summer","Autumn","Winter"});
			selector(159,"Time of day",scene.time,{"Automatic","Sunrise","Day","Sunset","Night"});
			selector(227,"Weather",scene.weather,{"Automatic","Clear","Cloudy","Mist","Rain","Snow"});
			Card(c,197,290,423,1,0xd7ddcf,0);
			toggle(301,"Depth of field",_view3d.depth_of_field);
			toggle(338,"Highlight tracks",_view3d.highlight);
		} else {
			heading("Your railway",StrMakeValid(GetString(STR_COMPANY_NAME,_local_company),{}));
			Card(c,196,86,425,83,0xdde8db,12);
			Title(213,110,380,GetString(STR_JUST_DATE_LONG,TimerGameCalendar::date),14,muted);
			Title(213,143,267,Cash(Company::Get(_local_company)->money),22,teal);
			Button(483,112,122,_pause_mode.Any()?"Resume":"Pause",[]{ClickToolbarButton(WID_TN_PAUSE);},true);
			Button(196,186,206,"Save game",[]{Files(SaveLoadOperation::Save);},true,40);
			Button(415,186,206,"Load game",[]{Files(SaveLoadOperation::Load);},false,40);
			Title(198,254,420,"TOOLS",12,muted);
			Button(196,273,130,"NewGRFs",[]{OpenDesk(Desk::Closed);ShowNewGRFSettings(!_networking && _settings_client.gui.UserIsAllowedToChangeNewGRFs(),true,true,_grfconfig);});
			Button(336,273,129,"Help",[]{OpenDesk(Desk::Closed);ShowHelpWindow();});
			Button(475,273,146,"Classic interface",[]{Toggle();});
			Button(196,337,206,"Main menu…",[]{AskExitToGameMenu();},false,34);
			Button(415,337,206,"Quit Diorama…",[]{AskExitGame();},false,34);
		}
	}

};

static void UpdateDesk(int w,int h,double s)
{
	static int last_w=0,last_h=0;
	static uint64_t tick=0;
	if (dirty_desk || last_w!=w || last_h!=h) {
		last_w=w; last_h=h;
		dirty_desk=true;
		navigation.Render(10*s,136*s,103,19+40*std::size(sections),s,[](auto c){
			Card(c,4,4,95,10+40*std::size(sections),ink,14);
			for(size_t i=0;i<std::size(sections);i++) {
				bool selected = desk==destinations[i] || (!i && desk>=Desk::Fleet && desk<=Desk::Industry) ||
					(i==1 && desk==Desk::Stock) || (i==3 && (desk==Desk::Keymap || desk==Desk::Display ||
					desk==Desk::Scene || desk==Desk::Settings || desk==Desk::Option));
				if(selected) Card(c,10,10+i*40,83,35,paper,9);
				Sheet{c}.Label(10,27+i*40,83,sections[i],14,selected?ink:paper);
			}
		});
	}
	if (desk==Desk::Closed) {
		if (workspace.w) Dismiss(workspace);
		controls.clear();
		list_bar={};
	} else if (dirty_desk || tick!=TimerGameTick::counter/8) {
		tick=TimerGameTick::counter/8;
		controls.clear();
		list_bar={};
		double sheet_scale=s;
		int offset=int(105*s), top=int(67*s);
#ifdef __ANDROID__
		if (h>w) {
			sheet_scale=std::min(w/660.,h/540.);
			offset=0;
			top=int(118*s);
		}
#endif
		workspace.Render((w-int(WIDTH*sheet_scale)+offset)/2,top,WIDTH,HEIGHT,sheet_scale,[](auto c){
			Sheet sheet{c};
			switch(desk) {
				case Desk::Depot: sheet.DepotPlan(); break;
				case Desk::Route: sheet.Route(); break;
				case Desk::Atlas: sheet.Atlas(); break;
				case Desk::Menu: case Desk::Scene: case Desk::Display: case Desk::Keymap: sheet.Menu(); break;
				case Desk::FileInfo: case Desk::Rename: case Desk::Name: case Desk::Folder: case Desk::Saves: sheet.SavedGames(); break;
				case Desk::Option: case Desk::Settings: sheet.Menu(); break;
				case Desk::Rules: case Desk::Times: sheet.Orders(); break;
				case Desk::Details: sheet.Detail(); break;
				case Desk::Accounts: sheet.Statement(); break;
				case Desk::Links: sheet.Links(); break;
				case Desk::Article: sheet.Article(); break;
				case Desk::Leave: sheet.Leave(); break;
				case Desk::Stock: sheet.Stock(); break;
				default: sheet.Dispatch(); break;
			}
		});
	}
	dirty_desk=false;
}

static bool DeskClick(int x,int y)
{
	if(!FrontPage() && navigation.Contains(x,y) && (desk==Desk::Closed || !workspace.Contains(x,y))) {
		int row=(y-navigation.y)/navigation.scale-10;
		if(row>=0 && row<int(std::size(sections))*40 && row%40<35 && x>=navigation.x+10*navigation.scale && x<navigation.x+93*navigation.scale) {
			auto target=destinations[row/40];
			OpenDesk(desk==target?Desk::Closed:target);
		}
		return true;
	}
	if(desk==Desk::Closed) return false;
	if(!FrontPage() && !workspace.Contains(x,y)) {
		OpenDesk(Desk::Closed);
		return true;
	}
	if(dirty_desk) return true;
	desk_x=FrontPage()?x:(x-workspace.x)/workspace.scale;
	desk_y=FrontPage()?y:(y-workspace.y)/workspace.scale;
	for(auto &b:controls) {
		if(desk_x>=b.x && desk_x<b.x+b.w && desk_y>=b.y && desk_y<b.y+b.h) {
			auto run=b.action;
			Refresh();
			run();
			break;
		}
	}
	return true;
}

// Search the save root independently of the folder last visited in the file browser.
static std::string LatestSave()
{
	namespace fs=std::filesystem;
	std::string latest;
	auto newest=fs::file_time_type::min();
	std::error_code ec;
	fs::recursive_directory_iterator it(OTTD2FS(FioFindDirectory(Subdirectory::Save)),fs::directory_options::skip_permission_denied,ec);
	for (; !ec && it!=fs::recursive_directory_iterator{}; it.increment(ec)) {
		auto name=FS2OTTD(it->path().filename().native());
		if (name.starts_with(".") || StrEqualsIgnoreCase(name,"Archive") || StrEqualsIgnoreCase(name,"autosave")) {
			it.disable_recursion_pending();
			continue;
		}
		std::error_code error;
		if (!StrEndsWithIgnoreCase(name,".sav") || it->is_symlink(error) || !it->is_regular_file(error)) continue;
		auto time=it->last_write_time(error);
		if (error || time<newest) continue;
		auto path=FS2OTTD(it->path().native());
		if (time==newest && path<=latest) continue;
		newest=time;
		latest=std::move(path);
	}
#ifdef __ANDROID__
	// The bundled demo is read-only from the menu. User saves always take priority.
	if (latest.empty()) {
		if (const char *base = SDL_AndroidGetInternalStoragePath()) {
			auto demo = fs::path(base) / "data/demo/Heritage Junction.sav";
			if (fs::is_regular_file(demo, ec)) return demo.string();
		}
	}
#endif
	return latest;
}

static constexpr int MANAGE_NEWGRF = -2, RESUME = -3;
/* Shared geometry keeps the launch screen and its hit targets in sync. */
static constexpr struct { int id; const char *name; int x,y,w,h; } actions[] = {
	{RESUME,"Resume",16,54,176,42},
	{WID_SGI_GENERATE_GAME,"New game",200,54,102,42},
	{WID_SGI_LOAD_GAME,"Load game",310,54,102,42},
	{WID_SGI_PLAY_SCENARIO,"Play scenario",16,105,192,30},
	{WID_SGI_PLAY_NETWORK,"Multiplayer",16,138,192,30},
	{WID_SGI_OPTIONS,"Options",16,183,192,30},
	{WID_SGI_HIGHSCORE,"High scores",16,216,192,30},
	{WID_SGI_HELP,"Help",16,260,192,32},
	{WID_SGI_PLAY_HEIGHTMAP,"Use heightmap",220,105,192,30},
	{WID_SGI_EDIT_SCENARIO,"Scenario editor",220,138,192,30},
	{WID_SGI_CONTENT_DOWNLOAD,"Online content",220,183,192,30},
	{MANAGE_NEWGRF,"NewGRFs",220,216,192,30},
	{WID_SGI_EXIT,"Quit Diorama",220,260,192,32}
};

int WelcomeAction(int x,int y,int width,int height)
{
	if (desk!=Desk::Closed) {
		DeskClick(x*WIDTH/width,(y-(height-width*HEIGHT/WIDTH)/2)*WIDTH/width);
		return -1;
	}
	x=x*428/width; y=y*428/width;
	auto selected=std::ranges::find_if(actions,[&](const auto &a){
		return x>=a.x && x<a.x+a.w && y>=a.y && y<a.y+a.h;
	});
	if (selected==std::end(actions)) return -1;
	int action=selected->id;
	if (action==RESUME) {
		auto path=LatestSave();
		if (path.empty()) { Refresh(); return -1; }
		_is_network_server=false;
		auto error=LoadChecked({FIOS_TYPE_FILE,0,GetEncodedString(STR_JUST_RAW_STRING,SaveTitle(path)),path});
		if (!error.empty()) {
			Files(SaveLoadOperation::Load);
			feedback=std::move(error);
		}
		return -1;
	}
	if (action==MANAGE_NEWGRF) { ShowNewGRFSettings(true,true,false,_grfconfig_newgame); return -1; }
	if (action==WID_SGI_HIGHSCORE) { OpenDesk(Desk::Scores); return -1; }
	if (action==WID_SGI_PLAY_HEIGHTMAP) { _is_network_server=false; Files(SaveLoadOperation::Load,AbstractFileType::Heightmap); return -1; }
	if (action==WID_SGI_GENERATE_GAME && !_ctrl_pressed) { _is_network_server=false; OpenDesk(Desk::NewGame); return -1; }
	if (action==WID_SGI_PLAY_SCENARIO) { _is_network_server=false; Files(SaveLoadOperation::Load,AbstractFileType::Scenario); return -1; }
	if (action==WID_SGI_LOAD_GAME) { _is_network_server=false; Files(SaveLoadOperation::Load); return -1; }
	if (action==WID_SGI_OPTIONS) { category=0; OpenDesk(Desk::Settings); return -1; }
	return action;
}

void PaintWelcome(int width,int height)
{
	static Panel welcome;
	static Desk cached=Desk::Closed;
	static int cached_font=0;
	if(cached_font!=font_percent || welcome.scale!=double(width)/428 || !welcome.w || cached!=desk || dirty_desk) {
		cached_font=font_percent;
		cached=desk;
		dirty_desk=false;
		controls.clear();
		list_bar={};
		welcome.Render(0,0,428,310,double(width)/428,[](auto c){
		ColourFor(c,ink);
		CGContextFillRect(c,CGRectMake(0,0,428,310));
		Sheet sheet{c};
		if (desk!=Desk::Closed) {
			double scale=428./WIDTH;
			CGContextTranslateCTM(c,0,(310-HEIGHT*scale)/2);
			CGContextScaleCTM(c,scale,scale);
			Card(c,4,4,WIDTH-8,HEIGHT-9,paper,14);
			switch (desk) {
				case Desk::Scores: sheet.Scores(); break;
				case Desk::NewGame: sheet.NewGame(); break;
				case Desk::Settings: case Desk::Option: sheet.Menu(); break;
				default: sheet.SavedGames(); break;
			}
			return;
		}
		ColourFor(c,0xffcc80);
		Icon(c,0,33);
		sheet.Title(55,26,238,"Diorama",23,paper);
		sheet.Label(316,26,96,"OpenTTD",13,0xb7d4c2);
		Card(c,16,101,396,150,paper,11);
		Card(c,214,112,1,128,0xd7ddcf,0);
		Card(c,28,175,372,1,0xd7ddcf,0);
		for(const auto &a:actions) {
			bool primary=a.id==WID_SGI_GENERATE_GAME || a.id==WID_SGI_LOAD_GAME;
			bool footer=a.id==WID_SGI_EXIT || a.id==WID_SGI_HELP;
			if (a.id==RESUME) {
				auto path=LatestSave();
				Card(c,a.x,a.y,a.w,a.h,path.empty()?0x27483f:0xffcc80,9);
				int colour=path.empty()?0xb7d4c2:ink;
				sheet.Label(a.x,a.y+13,a.w,path.ends_with("/data/demo/Heritage Junction.sav") ? "Play demo" : "Resume",16,colour);
				sheet.Label(a.x+4,a.y+30,a.w-8,path.empty()?"No saved games":SaveTitle(path),12,colour);
			} else if (primary || footer) {
				Card(c,a.x,a.y,a.w,a.h,footer?0x27483f:teal,9);
				sheet.Label(a.x,a.y+a.h/2,a.w,a.name,primary?14:13,paper);
			} else {
				sheet.Title(a.x+14,a.y+a.h/2,150,a.name,13);
				sheet.Label(a.x+166,a.y+a.h/2,22,"›",17,teal);
			}
		}
	});
	}
	// Clear palette indices before writing true-colour pixels with the 40 bpp blitter.
	DrawTouchPanel({0,0,width-1,height-1},0,Colour{0x17,0x33,0x2e});
	auto *d=_cur_dpi;
	int n=std::min<int>(d->width,welcome.w-d->left);
	if(n<=0) return;
	for(int y=0;y<d->height && y+d->top<std::min(height,welcome.h);y++) {
		std::copy_n(welcome.pixels.data()+(y+d->top)*welcome.w+d->left,n,static_cast<uint32_t*>(d->dst_ptr)+y*d->pitch);
	}
}

// Preserve OpenTTD's modal window lifetime, keyboard focus and actual widget bounds.
bool PaintDialog(Window *w,bool error,bool show_default,bool show_move)
{
	if (!enabled || (!Available() && !FrontPage()) || BlitterFactory::GetCurrentBlitter()->GetScreenDepth()!=32) return false;
	bool edit=w->window_class==WindowClass::QueryString;
	WidgetID caption=error?WidgetID(WID_EM_CAPTION):edit?WidgetID(WID_QS_CAPTION):WidgetID(WID_Q_CAPTION);
	auto rect=[&](WidgetID id){return w->GetWidget<NWidgetBase>(id)->GetCurrentRect();};
	auto cap=rect(caption);
	Panel surface;
	surface.Render(0,0,w->width,w->height,1,[&](auto c){
		ColourFor(c,error?ink:paper);
		CGContextFillRect(c,CGRectMake(0,0,w->width,w->height));
		ColourFor(c,error?0x9b4932:teal);
		CGContextFillRect(c,CGRectMake(0,0,w->width,cap.bottom+1));
		ColourFor(c,paper);
		double font=std::max(10.,cap.Height()*.72);
		Text(c,cap.left+cap.Width()/2,cap.top+cap.Height()/2,StrMakeValid(w->GetWidgetString(caption,error?STR_ERROR_MESSAGE_CAPTION:STR_EMPTY),{}),font,cap.Width()-6);
		Text(c,cap.left?cap.left/2:cap.right+(w->width-cap.right)/2,cap.top+cap.Height()/2,"×",font,font);
		auto button=[&](WidgetID id,StringID label,bool primary){
			auto r=rect(id);
			if (r.Width()<4 || r.Height()<4) return;
			Card(c,r.left+1,r.top,r.Width()-2,r.Height()-1,primary?teal:0xd9e6da,4);
			ColourFor(c,primary?paper:ink);
			Text(c,r.left+r.Width()/2,r.top+r.Height()/2,StrMakeValid(GetString(label),{}),font,r.Width()-6);
		};
		if (edit) {
			if (show_default) button(WID_QS_DEFAULT,STR_BUTTON_DEFAULT,false);
			if (show_move) button(WID_QS_MOVE,STR_BUTTON_MOVE,w->IsWidgetLowered(WID_QS_MOVE));
			button(WID_QS_CANCEL,STR_BUTTON_CANCEL,false);
			button(WID_QS_OK,STR_BUTTON_OK,true);
		} else if (!error) {
			button(WID_Q_NO,STR_QUIT_NO,false);
			button(WID_Q_YES,STR_QUIT_YES,true);
		}
	},false);
	DrawTouchPanel({0,0,int(w->width)-1,int(w->height)-1},0,Colour{0x17,0x33,0x2e});
	auto *d=_cur_dpi;
	for (int y=0;y<d->height && y+d->top<surface.h;++y) {
		std::copy_n(surface.pixels.data()+(y+d->top)*surface.w+d->left,std::min(d->width,surface.w-d->left),static_cast<uint32_t*>(d->dst_ptr)+y*d->pitch);
	}
	if (edit) w->GetWidget<NWidgetBase>(WID_QS_TEXT)->Draw(w);
	if (error) w->DrawWidget(rect(WID_EM_MESSAGE),WID_EM_MESSAGE);
	return true;
}

bool Present(Page page,uint32_t id)
{
	if (!enabled || !Available()) return false;
	switch (page) {
		case Page::Preferences: OpenDesk(Desk::Settings); break;
		case Page::Finances: OpenDesk(Desk::Economy); break;
		case Page::Load: case Page::Save:
			if (FindWindowById(WindowClass::SaveLoad,0) || (_networking && page==Page::Load)) return false;
			Files(page==Page::Load?SaveLoadOperation::Load:SaveLoadOperation::Save);
			break;
		case Page::Route: case Page::Timetable:
			if (!OwnTrain(VehicleID{id})) return false;
			route_id=VehicleID{id};
			OpenDesk(page==Page::Route?Desk::Route:Desk::Times);
			break;
		case Page::Depot:
			if (!IsValidTile(TileIndex{id}) || !IsRailDepotTile(TileIndex{id}) || !IsTileOwner(TileIndex{id},_local_company)) return false;
			OpenDepot(TileIndex{id});
			break;
	}
	return true;
}
