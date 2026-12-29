#pragma once
struct Window;
struct Rect;

struct NewsItem;
namespace Diorama {
enum class Item { None, Tile, Rail, Station, Town, Industry, News };
enum class Face { Panel, Field, Button, Pressed, Selected, Header, Disabled };
inline thread_local bool specialist = false;
enum class Page { Preferences, Finances, Route, Timetable, Depot, Save, Load };
#if (defined(WITH_COCOA) || defined(__ANDROID__)) && defined(WITH_OPENGL)
#ifdef __ANDROID__
bool HighDetail();
bool TextEntry();
#endif
bool UseSpecialistStyle(const Window *w);
void Surface(const Rect &r,Face face);
void ControlFace(const Rect &r,std::string_view text,bool active=false,bool title=false);
bool PresentExit(bool quit, void (*confirm)(Window *, bool));
bool Present(Page page,uint32_t id=0);
bool PaintDialog(Window *w,bool error=false,bool show_default=false,bool show_move=false);
void PaintWelcome(int width, int height);
int WelcomeAction(int x, int y, int width, int height);
bool Replaces(const Window *w);
bool DragMenuScroll(int x,int y,bool start,double &grab);
bool ScrollMenu(int x,int y,double delta);
bool Click(int x, int y);
bool Toggle();
bool Inspect(Item kind, uint32_t id);
bool Notify(const NewsItem &news);
void ResetInspector();
float LabelScale();
void LoadPreferences();
bool CameraKey(uint key, bool down, bool repeat);
void ReleaseMovement();
bool SearchKey(uint code, char32_t key);
void Update();
bool MoveCamera(float seconds);
void StopCamera();
void Draw(int left, int top, int right, int bottom);
#else
inline bool UseSpecialistStyle(const Window *) {return false;}
inline void Surface(const Rect &,Face) {}
inline void ControlFace(const Rect &,std::string_view,bool=false,bool=false) {}
inline bool PaintDialog(Window *,bool=false,bool=false,bool=false) {return false;}
inline bool PresentExit(bool, void (*)(Window *, bool)) {return false;}
inline bool Present(Page,uint32_t=0) {return false;}
inline bool Replaces(const Window *) { return false; }
inline bool DragMenuScroll(int,int,bool,double &) {return false;}
inline bool ScrollMenu(int,int,double) {return false;}
inline bool Click(int, int) { return false; }
inline bool Inspect(Item kind, uint32_t id) { return false; }
inline bool Notify(const NewsItem &news) { return false; }
inline void ResetInspector() {}
inline float LabelScale() { return 1.f; }
inline void LoadPreferences() {}
inline bool CameraKey(uint, bool, bool) { return false; }
inline void ReleaseMovement() {}
inline bool SearchKey(uint code, char32_t key) { return false; }
inline bool Toggle() { return false; }
inline void Update() {}
inline bool MoveCamera(float) { return false; }
inline void StopCamera() {}
inline void Draw(int, int, int, int) {}
#endif
}
