/** Draw specialist windows using the native widget rectangles and hit tests. */
bool UseSpecialistStyle(const Window *w)
{
	if (!enabled || (_game_mode!=GameMode::Menu && _game_mode!=GameMode::Editor && !Available() &&
			w->window_class!=WindowClass::ModalProgress)) return false;
	if (BlitterFactory::GetCurrentBlitter()->GetScreenDepth()!=32) return false;
	switch (w->window_class) {
		case WindowClass::MainWindow: case WindowClass::SelectGame: case WindowClass::Highscore:
		case WindowClass::Endscreen: case WindowClass::Console: case WindowClass::ToolTips:
		case WindowClass::QueryString: case WindowClass::ErrorMessage: case WindowClass::ConfirmPopupQuery:
		case WindowClass::News: case WindowClass::ExtraViewport: return false;
		default: return true;
	}
}

/** Flat panels also clear the blitter's palette-animation layer. */
void Surface(const Rect &r, Face face)
{
	if (r.Width()<=0 || r.Height()<=0) return;
	constexpr Colour forest{0x19,0x39,0x34}, field{0x10,0x2b,0x28}, accent{0x00,0x69,0x5b};
	switch (face) {
		case Face::Panel: DrawTouchPanel(r,0,forest); break;
		case Face::Field: DrawTouchPanel(r,0,field); break;
		case Face::Header: DrawTouchPanel(r,0,accent); break;
		case Face::Selected: DrawTouchPanel(r,0,Colour{0x26,0x65,0x57}); break;
		case Face::Disabled: DrawTouchShade(r,forest,0.55f); break;
		case Face::Button: case Face::Pressed:
			DrawTouchPanel(r,0,forest);
			DrawTouchPanel(r.Width()>4 && r.Height()>4?r.Shrink(1):r,5,face==Face::Pressed?accent:Colour{0x39,0x59,0x51});
			break;
	}
}

/** Render one clipped Core Text control. Do not retain window or widget pointers. */
void ControlFace(const Rect &r,std::string_view text,bool active,bool title)
{
	auto *d=_cur_dpi;
	int x=std::max(r.left,d->left),y=std::max(r.top,d->top);
	int width=std::min(r.right+1,d->left+d->width)-x;
	int height=std::min(r.bottom+1,d->top+d->height)-y;
	if (width<=0 || height<=0) return;
	Surface(r,title?Face::Header:Face::Panel);
	auto *dst=static_cast<uint32_t *>(d->dst_ptr)+(y-d->top)*d->pitch+x-d->left;
#ifdef __ANDROID__
	AndroidCanvas canvas;
	auto c=&canvas;
	CGContextTranslateCTM(c,r.left-x,r.top-y);
	Card(c,0,0,r.Width(),r.Height(),title?teal:ink,0);
#else
	auto space=CGColorSpaceCreateDeviceRGB();
	auto c=CGBitmapContextCreate(dst,width,height,8,4*d->pitch,space,kCGImageAlphaPremultipliedFirst|uint32_t(kCGBitmapByteOrder32Little));
	CGColorSpaceRelease(space);
	if (!c) return;
	CGContextTranslateCTM(c,r.left-x,height+r.top-y);
	CGContextScaleCTM(c,1,-1);
#endif
	int w=r.Width(),h=r.Height();
	if (!title && w>3 && h>3) Card(c,1,1,w-2,h-2,active?teal:0xe7ecdf,std::min({6,(w-2)/2,(h-2)/2}));
	ColourFor(c,title||active?paper:ink);
	auto label=StrMakeValid(std::string(text),StringValidationSetting::ReplaceTabCrNlWithSpace);
	if (!label.empty() && w>5) Text(c,w*.5,h*.5,label,std::min(h*.72,double(ScaleGUITrad(title?13:12))),w-5);
#ifdef __ANDROID__
	canvas.Flush(dst,width,height,d->pitch);
#else
	CGContextRelease(c);
#endif
}
