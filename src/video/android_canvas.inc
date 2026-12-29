/** Android Canvas backend for shared Diorama panels. Batch each surface into one JNI call.
 * The command buffer is borrowed only while renderPanel is running. */
struct CGPoint { double x,y; };
struct PanelRect { double x,y,w,h; };
static PanelRect CGRectMake(double x,double y,double w,double h) {return {x,y,w,h};}
struct AndroidCanvas {
	std::vector<uint8_t> data;
	void Put(float f) {
		auto bytes=std::bit_cast<std::array<uint8_t,4>>(f);
		data.insert(data.end(),bytes.begin(),bytes.end());
	}
	void Emit(uint8_t op, std::initializer_list<double> args={}) {
		data.push_back(op);
		for (auto v:args) Put(float(v));
	}
	void Rect(uint8_t op, PanelRect r) {Emit(op,{r.x,r.y,r.w,r.h});}

	void Flush(uint32_t *dst,int w,int h,int pitch) {
		if (data.empty() || w<=0 || h<=0) return;
		auto *env=static_cast<JNIEnv *>(SDL_AndroidGetJNIEnv());
		if (!env || env->PushLocalFrame(8)<0) return;
		auto activity=static_cast<jobject>(SDL_AndroidGetActivity());
		if (activity) {
			auto cls=env->GetObjectClass(activity);
			auto render=env->GetStaticMethodID(cls,"renderPanel","(Ljava/nio/ByteBuffer;II)[I");
			if (render) {
				auto buffer=env->NewDirectByteBuffer(data.data(),data.size());
				auto pixels=static_cast<jintArray>(env->CallStaticObjectMethod(cls,render,buffer,w,h));
				if (!env->ExceptionCheck() && pixels && env->GetArrayLength(pixels)>=w*h) {
					if (pitch==w) env->GetIntArrayRegion(pixels,0,w*h,reinterpret_cast<jint *>(dst));
					else for(int y=0;y<h;++y) env->GetIntArrayRegion(pixels,w*y,w,reinterpret_cast<jint *>(dst+pitch*y));
				}
			}
		}
		if (env->ExceptionCheck()) {env->ExceptionDescribe();env->ExceptionClear();}
		env->PopLocalFrame(nullptr);
	}
};
using CGContextRef = AndroidCanvas *;
static void ColourFor(CGContextRef c,int rgb) {c->Emit(1,{double(rgb)});}
static void Card(CGContextRef c,double x,double y,double w,double h,int rgb,int radius=12) {
	ColourFor(c,rgb);
	c->Emit(2,{x,y,w,h,double(radius)});
}
static void Text(CGContextRef c,double x,double y,const std::string &str,double size,double width,bool leading=false) {
	c->Emit(3,{x,y,size*font_percent/100.,width,leading?1.:0.,double(str.size())});
	c->data.insert(c->data.end(),str.begin(),str.end());
}
static void CGContextSaveGState(CGContextRef c){c->Emit(4);}
static void CGContextRestoreGState(CGContextRef c){c->Emit(5);}
static void CGContextTranslateCTM(CGContextRef c,double x,double y){c->Emit(6,{x,y});}
static void CGContextScaleCTM(CGContextRef c,double x,double y){c->Emit(7,{x,y});}
static void CGContextRotateCTM(CGContextRef c,double radians){c->Emit(8,{radians});}
static void CGContextSetLineWidth(CGContextRef c,double w){c->Emit(9,{w});}
static void CGContextMoveToPoint(CGContextRef c,double x,double y){c->Emit(10,{x,y});}
static void CGContextAddLineToPoint(CGContextRef c,double x,double y){c->Emit(11,{x,y});}
static void CGContextStrokePath(CGContextRef c){c->Emit(12);}
static void CGContextAddLines(CGContextRef c,const CGPoint *points,size_t count){
	for(size_t i=0;i<count;++i)c->Emit(i?11:10,{points[i].x,points[i].y});
}
static void CGContextAddArc(CGContextRef c,double x,double y,double r,double start,double end,int){
	c->Emit(13,{x,y,r,start,end});
}
static void CGContextFillEllipseInRect(CGContextRef c,PanelRect r){c->Rect(14,r);}
static void CGContextStrokeEllipseInRect(CGContextRef c,PanelRect r){c->Rect(15,r);}
static void CGContextClipToRect(CGContextRef c,PanelRect r){c->Rect(16,r);}
static void CGContextFillRect(CGContextRef c,PanelRect r){c->Rect(17,r);}
static constexpr int kCGLineCapRound=0,kCGLineJoinRound=0;
static void CGContextSetLineCap(CGContextRef,int) {}
static void CGContextSetLineJoin(CGContextRef,int) {}
