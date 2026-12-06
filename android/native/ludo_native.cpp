#include "ludo_ffi.h"

#include <android/input.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <android/looper.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "MasterLudo", __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "MasterLudo", __VA_ARGS__)
static constexpr int LOOPER_INPUT = 1;

struct Color { float r, g, b, a; };
struct Point { float x, y; };
struct Rect { float x, y, w, h; };
struct Vertex { float x, y, r, g, b, a; };

static constexpr Color BG{0.035f,0.055f,0.095f,1};
static constexpr Color PANEL{0.075f,0.105f,0.165f,1};
static constexpr Color CREAM{0.97f,0.965f,0.925f,1};
static constexpr Color MUTED{0.60f,0.67f,0.77f,1};
static constexpr Color GOLD{1.0f,0.73f,0.20f,1};
static constexpr std::array<Color,4> COLORS{{
    {0.07f,0.15f,0.55f,1}, {0.91f,0.035f,0.065f,1},
    {0.045f,0.52f,0.27f,1}, {0.99f,0.88f,0.015f,1}
}};
static constexpr const char* NAMES[4] = {"BLUE","RED","GREEN","YELLOW"};
static constexpr Color BOARD_WHITE{0.985f,0.985f,0.975f,1};
static constexpr Color BOARD_LINE{0.055f,0.055f,0.055f,1};

static Color blend(Color a, Color b, float f) {
    return {a.r+(b.r-a.r)*f,a.g+(b.g-a.g)*f,a.b+(b.b-a.b)*f,a.a+(b.a-a.a)*f};
}

class Renderer {
public:
    ~Renderer() { shutdown(); }
    Renderer() = default;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool setWindow(ANativeWindow* window) {
        if (window == nativeWindow_ && ready()) return true;
        shutdown();
        if (!window) return false;
        ANativeWindow_acquire(window);
        nativeWindow_ = window;

        display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        EGLint major=0, minor=0;
        if (display_ == EGL_NO_DISPLAY || eglInitialize(display_, &major, &minor) != EGL_TRUE) {
            LOGE("EGL display initialization failed");
            shutdown();
            return false;
        }
        const EGLint attrs[] = {
            EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,
            EGL_SURFACE_TYPE,EGL_WINDOW_BIT,
            EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE
        };
        EGLConfig config=nullptr;
        EGLint count=0;
        if (eglChooseConfig(display_, attrs, &config, 1, &count) != EGL_TRUE || count==0) {
            LOGE("EGL config selection failed");
            shutdown();
            return false;
        }
        EGLint visual=0;
        eglGetConfigAttrib(display_,config,EGL_NATIVE_VISUAL_ID,&visual);
        ANativeWindow_setBuffersGeometry(nativeWindow_,0,0,visual);
        surface_=eglCreateWindowSurface(display_,config,nativeWindow_,nullptr);
        const EGLint contextAttrs[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
        context_=eglCreateContext(display_,config,EGL_NO_CONTEXT,contextAttrs);
        if (surface_==EGL_NO_SURFACE || context_==EGL_NO_CONTEXT ||
            eglMakeCurrent(display_,surface_,surface_,context_)!=EGL_TRUE) {
            LOGE("EGL surface/context creation failed: 0x%x",eglGetError());
            shutdown();
            return false;
        }
        width_=ANativeWindow_getWidth(nativeWindow_);
        height_=ANativeWindow_getHeight(nativeWindow_);
        if (!createProgram()) { shutdown(); return false; }
        glGenBuffers(1,&buffer_);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
        glDisable(GL_DEPTH_TEST);
        glViewport(0,0,width_,height_);
        if (eglSwapInterval(display_, 1) != EGL_TRUE) {
            LOGE("Unable to enable EGL vsync: 0x%x", eglGetError());
        }
        resetSceneTransform();
        LOGI("Native renderer initialized: %dx%d",width_,height_);
        return true;
    }

    bool ready() const {
        return display_!=EGL_NO_DISPLAY && surface_!=EGL_NO_SURFACE &&
               context_!=EGL_NO_CONTEXT && program_!=0;
    }
    int width() const { return width_; }
    int height() const { return height_; }

    void setSceneTransform(float offsetX, float alpha) {
        transformOffsetX_ = offsetX;
        transformAlpha_ = std::clamp(alpha, 0.0f, 1.0f);
    }
    void resetSceneTransform() {
        transformOffsetX_ = 0.0f;
        transformAlpha_ = 1.0f;
    }

    void shutdown() {
        if (display_!=EGL_NO_DISPLAY) {
            eglMakeCurrent(display_,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
            if (buffer_) glDeleteBuffers(1,&buffer_);
            if (program_) glDeleteProgram(program_);
            if (surface_!=EGL_NO_SURFACE) eglDestroySurface(display_,surface_);
            if (context_!=EGL_NO_CONTEXT) eglDestroyContext(display_,context_);
            eglTerminate(display_);
        }
        display_=EGL_NO_DISPLAY; surface_=EGL_NO_SURFACE; context_=EGL_NO_CONTEXT;
        program_=0; buffer_=0; nativeWindow_=nullptr; width_=height_=0;
        vertices_.clear();
    }

    void begin() {
        if (!ready()) return;
        eglMakeCurrent(display_,surface_,surface_,context_);
        EGLint w=0,h=0;
        eglQuerySurface(display_,surface_,EGL_WIDTH,&w);
        eglQuerySurface(display_,surface_,EGL_HEIGHT,&h);
        if (w>0 && h>0) { width_=w; height_=h; }
        glViewport(0,0,width_,height_);
        resetSceneTransform();
        glClearColor(BG.r,BG.g,BG.b,BG.a);
        glClear(GL_COLOR_BUFFER_BIT);
        vertices_.clear();
    }

    void finish() {
        if (!ready()) return;
        glUseProgram(program_);
        glUniform2f(viewport_,static_cast<float>(width_),static_cast<float>(height_));
        glBindBuffer(GL_ARRAY_BUFFER,buffer_);
        glBufferData(GL_ARRAY_BUFFER,vertices_.size()*sizeof(Vertex),vertices_.data(),GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(pos_);
        glEnableVertexAttribArray(col_);
        glVertexAttribPointer(pos_,2,GL_FLOAT,GL_FALSE,sizeof(Vertex),reinterpret_cast<void*>(offsetof(Vertex,x)));
        glVertexAttribPointer(col_,4,GL_FLOAT,GL_FALSE,sizeof(Vertex),reinterpret_cast<void*>(offsetof(Vertex,r)));
        glDrawArrays(GL_TRIANGLES,0,static_cast<GLsizei>(vertices_.size()));
        glDisableVertexAttribArray(pos_);
        glDisableVertexAttribArray(col_);
        glBindBuffer(GL_ARRAY_BUFFER,0);
        if (eglSwapBuffers(display_,surface_)!=EGL_TRUE) {
            const EGLint error=eglGetError();
            if (error!=EGL_BAD_SURFACE && error!=EGL_CONTEXT_LOST) LOGE("Swap failed: 0x%x",error);
        }
    }

    void triangle(Point a,Point b,Point c,Color color) {
        push(a,color); push(b,color); push(c,color);
    }
    void rect(float x,float y,float w,float h,Color color) {
        if (w<=0 || h<=0) return;
        Point a{x,y},b{x+w,y},c{x+w,y+h},d{x,y+h};
        triangle(a,b,c,color); triangle(a,c,d,color);
    }
    void outline(float x,float y,float w,float h,float t,Color c) {
        rect(x,y,w,t,c); rect(x,y+h-t,w,t,c);
        rect(x,y,t,h,c); rect(x+w-t,y,t,h,c);
    }
    void circle(float x,float y,float radius,Color color,int segments=20) {
        Point center{x,y};
        for(int i=0;i<segments;i++) {
            float a0=6.2831853f*i/segments, a1=6.2831853f*(i+1)/segments;
            triangle(center,{x+std::cos(a0)*radius,y+std::sin(a0)*radius},
                     {x+std::cos(a1)*radius,y+std::sin(a1)*radius},color);
        }
    }
    void text(const std::string& value,float x,float y,float scale,Color color) {
        float pen=x;
        for(unsigned char raw:value) {
            char ch=static_cast<char>(std::toupper(raw));
            const uint8_t* rows=glyph(ch);
            if(rows) {
                for(int row=0;row<7;row++) for(int col=0;col<5;col++)
                    if(rows[row]&(1u<<(4-col))) rect(pen+col*scale,y+row*scale,scale*.82f,scale*.82f,color);
            }
            pen+=6.0f*scale;
        }
    }
    void button(Rect box,const std::string& label,Color fill,Color ink,float scale=2.5f) {
        rect(box.x,box.y+3,box.w,box.h,{0,0,0,.20f});
        rect(box.x,box.y,box.w,box.h,fill);
        outline(box.x,box.y,box.w,box.h,1.2f,blend(fill,CREAM,.22f));
        float tw=label.size()*6.0f*scale;
        text(label,box.x+(box.w-tw)*.5f,box.y+(box.h-7.0f*scale)*.5f,scale,ink);
    }

private:
    struct Glyph { char c; uint8_t row[7]; };
    static const uint8_t* glyph(char ch) {
        static const Glyph f[]={
            {'A',{14,17,17,31,17,17,17}},{'B',{30,17,17,30,17,17,30}},
            {'C',{14,17,16,16,16,17,14}},{'D',{30,17,17,17,17,17,30}},
            {'E',{31,16,16,30,16,16,31}},{'F',{31,16,16,30,16,16,16}},
            {'G',{14,17,16,23,17,17,15}},{'H',{17,17,17,31,17,17,17}},
            {'I',{31,4,4,4,4,4,31}},{'J',{7,2,2,2,18,18,12}},
            {'K',{17,18,20,24,20,18,17}},{'L',{16,16,16,16,16,16,31}},
            {'M',{17,27,21,21,17,17,17}},{'N',{17,25,25,21,19,19,17}},
            {'O',{14,17,17,17,17,17,14}},{'P',{30,17,17,30,16,16,16}},
            {'Q',{14,17,17,17,21,18,13}},{'R',{30,17,17,30,20,18,17}},
            {'S',{15,16,16,14,1,1,30}},{'T',{31,4,4,4,4,4,4}},
            {'U',{17,17,17,17,17,17,14}},{'V',{17,17,17,17,17,10,4}},
            {'W',{17,17,17,21,21,21,10}},{'X',{17,17,10,4,10,17,17}},
            {'Y',{17,17,10,4,4,4,4}},{'Z',{31,1,2,4,8,16,31}},
            {'0',{14,17,19,21,25,17,14}},{'1',{4,12,4,4,4,4,14}},
            {'2',{14,17,1,2,4,8,31}},{'3',{30,1,1,14,1,1,30}},
            {'4',{2,6,10,18,31,2,2}},{'5',{31,16,16,30,1,1,30}},
            {'6',{14,16,16,30,17,17,14}},{'7',{31,1,2,4,8,8,8}},
            {'8',{14,17,17,14,17,17,14}},{'9',{14,17,17,15,1,1,14}},
            {'!',{4,4,4,4,4,0,4}},{'-',{0,0,0,31,0,0,0}},
            {':',{0,4,4,0,4,4,0}},{'/',{1,2,2,4,8,8,16}},
            {'?',{14,17,1,2,4,0,4}}
        };
        for(const Glyph& g:f) if(g.c==ch) return g.row;
        return nullptr;
    }
    void push(Point p,Color c) {
        vertices_.push_back({
            p.x + transformOffsetX_,
            p.y,
            c.r,
            c.g,
            c.b,
            std::clamp(c.a * transformAlpha_, 0.0f, 1.0f)
        });
    }
    GLuint compile(GLenum type,const char* source) {
        GLuint shader=glCreateShader(type);
        glShaderSource(shader,1,&source,nullptr);
        glCompileShader(shader);
        GLint ok=0; glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
        if(ok!=GL_TRUE) {
            GLint n=0; glGetShaderiv(shader,GL_INFO_LOG_LENGTH,&n);
            std::vector<char> log(std::max(n,1));
            glGetShaderInfoLog(shader,n,nullptr,log.data());
            LOGE("Shader compile failed: %s",log.data());
            glDeleteShader(shader); return 0;
        }
        return shader;
    }
    bool createProgram() {
        const char* vs=
            "attribute vec2 aPosition;attribute vec4 aColor;uniform vec2 uViewport;varying vec4 vColor;"
            "void main(){vec2 p=vec2(aPosition.x/uViewport.x*2.0-1.0,1.0-aPosition.y/uViewport.y*2.0);"
            "gl_Position=vec4(p,0.0,1.0);vColor=aColor;}";
        const char* fs="precision mediump float;varying vec4 vColor;void main(){gl_FragColor=vColor;}";
        GLuint v=compile(GL_VERTEX_SHADER,vs),f=compile(GL_FRAGMENT_SHADER,fs);
        if(!v||!f) return false;
        program_=glCreateProgram(); glAttachShader(program_,v); glAttachShader(program_,f);
        glLinkProgram(program_); glDeleteShader(v); glDeleteShader(f);
        GLint ok=0; glGetProgramiv(program_,GL_LINK_STATUS,&ok);
        if(ok!=GL_TRUE) { LOGE("Program link failed"); glDeleteProgram(program_); program_=0; return false; }
        pos_=glGetAttribLocation(program_,"aPosition");
        col_=glGetAttribLocation(program_,"aColor");
        viewport_=glGetUniformLocation(program_,"uViewport");
        return pos_>=0&&col_>=0&&viewport_>=0;
    }

    ANativeWindow* nativeWindow_=nullptr;
    EGLDisplay display_=EGL_NO_DISPLAY;
    EGLSurface surface_=EGL_NO_SURFACE;
    EGLContext context_=EGL_NO_CONTEXT;
    GLuint program_=0,buffer_=0;
    GLint pos_=-1,col_=-1,viewport_=-1;
    int width_=0,height_=0;
    float transformOffsetX_=0.0f;
    float transformAlpha_=1.0f;
    std::vector<Vertex> vertices_;
};

static constexpr std::array<Point,52> TRACK{{
    {1,6},{2,6},{3,6},{4,6},{5,6},{6,5},{6,4},{6,3},{6,2},{6,1},{6,0},
    {7,0},{8,0},{8,1},{8,2},{8,3},{8,4},{8,5},{9,6},{10,6},{11,6},{12,6},
    {13,6},{14,6},{14,7},{14,8},{13,8},{12,8},{11,8},{10,8},{9,8},{8,9},
    {8,10},{8,11},{8,12},{8,13},{8,14},{7,14},{6,14},{6,13},{6,12},{6,11},
    {6,10},{6,9},{5,8},{4,8},{3,8},{2,8},{1,8},{0,8},{0,7},{0,6}
}};
static constexpr std::array<std::array<Point,6>,4> LANES{{
    {{{1,7},{2,7},{3,7},{4,7},{5,7},{6,7}}},
    {{{7,1},{7,2},{7,3},{7,4},{7,5},{7,6}}},
    {{{13,7},{12,7},{11,7},{10,7},{9,7},{8,7}}},
    {{{7,13},{7,12},{7,11},{7,10},{7,9},{7,8}}}
}};
static constexpr int SAFE[8]={0,8,13,21,26,34,39,47};

struct Layout { float left,top,cell,side; };
using AnimationClock = std::chrono::steady_clock;

struct TokenMotion {
    bool active=false;
    float from=-1.0f;
    float to=-1.0f;
    AnimationClock::time_point started{};
    std::chrono::milliseconds duration{0};
};

struct GameAnimations {
    std::array<std::array<TokenMotion,4>,4> tokens{};
    bool diceActive=false;
    AnimationClock::time_point diceStarted{};
};

struct SceneTransition {
    bool active=false;
    float direction=1.0f;
    AnimationClock::time_point started{};
};

static float clampUnit(float value) {
    return std::clamp(value,0.0f,1.0f);
}
static float easeInOutCubic(float value) {
    const float t=clampUnit(value);
    return t<0.5f ? 4.0f*t*t*t : 1.0f-std::pow(-2.0f*t+2.0f,3.0f)*0.5f;
}
static float easeOutCubic(float value) {
    const float t=clampUnit(value);
    return 1.0f-std::pow(1.0f-t,3.0f);
}
static void beginSceneTransition(SceneTransition& transition,float direction,
                                 AnimationClock::time_point now) {
    transition.active=true;
    transition.direction=direction;
    transition.started=now;
}
static bool anyGameAnimationActive(const GameAnimations& animations,
                                   AnimationClock::time_point now) {
    for(const auto& player:animations.tokens) for(const TokenMotion& motion:player) {
        if(motion.active && now-motion.started<motion.duration) return true;
    }
    return animations.diceActive &&
           now-animations.diceStarted<std::chrono::milliseconds(460);
}
static void updateGameAnimations(GameAnimations& animations,const MlSnapshot& previous,
                                 const MlSnapshot& current,AnimationClock::time_point now) {
    if(previous.phase==2 && current.phase==0) return;
    for(uint32_t player=0;player<4;player++) for(uint32_t token=0;token<4;token++) {
        const int32_t from=previous.token_progress[player*4u+token];
        const int32_t to=current.token_progress[player*4u+token];
        if(from==to) continue;
        const int distance=std::abs(to-from);
        const int durationMs=std::clamp(distance*92,160,820);
        TokenMotion& motion=animations.tokens[player][token];
        motion.active=true;
        motion.from=static_cast<float>(from);
        motion.to=static_cast<float>(to);
        motion.started=now;
        motion.duration=std::chrono::milliseconds(durationMs);
    }
    if(current.phase==1 && current.dice>0 &&
       (previous.phase!=1 || previous.dice!=current.dice)) {
        animations.diceActive=true;
        animations.diceStarted=now;
    }
}
static Layout layoutFor(const Renderer& r) {
    float w=static_cast<float>(r.width()),h=static_cast<float>(r.height());
    float side=std::max(220.0f,std::min(w-28.0f,h*.535f));
    return {(w-side)*.5f,96.0f,side/15.0f,side};
}
static Point yard(uint32_t p,uint32_t t) {
    static const Point centers[4][4]={
        {{2,2},{4,2},{2,4},{4,4}},
        {{11,2},{13,2},{11,4},{13,4}},
        {{11,11},{13,11},{11,13},{13,13}},
        {{2,11},{4,11},{2,13},{4,13}}
    };
    return centers[p&3u][t&3u];
}
static Point lerpPoint(Point from,Point to,float amount) {
    const float t=clampUnit(amount);
    return {from.x+(to.x-from.x)*t,from.y+(to.y-from.y)*t};
}

static Point tokenPositionAtProgress(uint32_t p,uint32_t t,const Layout& b,float progress) {
    static const Point off[4]={{-.15f,-.15f},{.15f,-.15f},{-.15f,.15f},{.15f,.15f}};
    static const Point homeOff[4]={{-.30f,-.30f},{.30f,-.30f},{-.30f,.30f},{.30f,.30f}};

    const auto atStep=[&](int step) -> Point {
        if(step>=58) {
            return {b.left+b.cell*(7.5f+homeOff[t].x),
                    b.top+b.cell*(7.5f+homeOff[t].y)};
        }
        if(step<0) {
            const Point q=yard(p,t);
            return {b.left+b.cell*(q.x+off[t].x),
                    b.top+b.cell*(q.y+off[t].y)};
        }
        Point q{};
        if(step<=51) q=TRACK[(p*13u+static_cast<uint32_t>(step))%52u];
        else q=LANES[p][static_cast<size_t>(step-52)];
        return {b.left+(q.x+.5f+off[t].x)*b.cell,
                b.top+(q.y+.5f+off[t].y)*b.cell};
    };

    if(progress<0.0f) {
        return lerpPoint(atStep(-1),atStep(0),progress+1.0f);
    }
    const float bounded=std::clamp(progress,0.0f,58.0f);
    const int lower=static_cast<int>(std::floor(bounded));
    const int upper=std::min(58,lower+1);
    return lerpPoint(atStep(lower),atStep(upper),bounded-static_cast<float>(lower));
}

static Point tokenPosition(const MlSnapshot& s,uint32_t p,uint32_t t,const Layout& b) {
    return tokenPositionAtProgress(p,t,b,static_cast<float>(s.token_progress[p*4u+t]));
}
static bool hit(Rect r,float x,float y) { return x>=r.x&&y>=r.y&&x<=r.x+r.w&&y<=r.y+r.h; }
static Rect rollRect(const Renderer& r,const Layout& b) {
    return {r.width()*.5f-104.0f,b.top+b.side+98.0f,208,55};
}
static Rect menuRect(const Renderer& r) { return {r.width()-100.0f,20,82,38}; }

static void drawMenu(Renderer& r,uint32_t count) {
    float w=r.width(),h=r.height(),cx=w*.5f,ty=h*.34f;
    r.text("MASTER LUDO",24,h*.18f,4.0f,CREAM);
    r.text("CLASSIC BOARD GAME",28,h*.18f+42,1.8f,MUTED);
    for(int p=0;p<4;p++) {
        float x=cx+(p-1.5f)*std::min(58.0f,w*.14f);
        r.circle(x,ty+3,21,{0,0,0,.25f});
        r.circle(x,ty,20,COLORS[p]);
        r.circle(x-5,ty-6,4,{1,1,1,.85f});
    }
    r.text("CHOOSE PLAYERS",25,h*.48f,2.2f,CREAM);
    float gap=10, bw=(w-56-2*gap)/3, y=h*.53f;
    for(uint32_t i=0;i<3;i++) {
        Rect b{28+i*(bw+gap),y,bw,60};
        r.button(b,std::to_string(i+2)+" PLAYERS",count==i+2?COLORS[1]:PANEL,CREAM,1.65f);
    }
    r.button({w*.16f,h*.67f,w*.68f,68},"PLAY GAME",COLORS[0],CREAM,3.0f);
    r.text("OFFLINE PASS AND PLAY",25,h*.82f,1.8f,MUTED);
    r.text("ROLL A SIX TO START",25,h*.82f+27,1.7f,MUTED);
}

static void drawSegment(Renderer& r,Point from,Point to,float thickness,Color color) {
    const float dx=to.x-from.x,dy=to.y-from.y;
    const float length=std::sqrt(dx*dx+dy*dy);
    if(length<=0.001f) return;
    const float nx=-dy/length*(thickness*.5f);
    const float ny= dx/length*(thickness*.5f);
    Point a{from.x+nx,from.y+ny};
    Point b{to.x+nx,to.y+ny};
    Point c{to.x-nx,to.y-ny};
    Point d{from.x-nx,from.y-ny};
    r.triangle(a,b,c,color);
    r.triangle(a,c,d,color);
}

static void drawArrow(Renderer& r,Point center,Point direction,float size,Color color) {
    const float length=std::sqrt(direction.x*direction.x+direction.y*direction.y);
    if(length<=0.001f) return;
    const Point dir{direction.x/length,direction.y/length};
    const Point normal{-dir.y,dir.x};
    const Point shaftStart{center.x-dir.x*size*.43f,center.y-dir.y*size*.43f};
    const Point shaftEnd{center.x+dir.x*size*.10f,center.y+dir.y*size*.10f};
    const Point tip{center.x+dir.x*size*.49f,center.y+dir.y*size*.49f};
    drawSegment(r,shaftStart,shaftEnd,size*.105f,color);
    const Point baseA{center.x+dir.x*size*.08f+normal.x*size*.24f,
                      center.y+dir.y*size*.08f+normal.y*size*.24f};
    const Point baseB{center.x+dir.x*size*.08f-normal.x*size*.24f,
                      center.y+dir.y*size*.08f-normal.y*size*.24f};
    r.triangle(baseA,tip,baseB,color);
}

static void drawBoard(Renderer& r,const MlSnapshot& s,const Layout& b,
                      GameAnimations& animations,AnimationClock::time_point now) {
    const float l=b.left,t=b.top,c=b.cell;
    const float gridWidth=std::max(1.0f,c*.035f);
    const float homeBorder=std::max(1.25f,c*.055f);

    r.rect(l-5,t-5,b.side+10,b.side+10,{0,0,0,.24f});
    r.rect(l,t,b.side,b.side,BOARD_WHITE);

    const Point homeOrigins[4]={{0,0},{9,0},{9,9},{0,9}};
    for(uint32_t p=0;p<4;p++) {
        const float x=l+homeOrigins[p].x*c;
        const float y=t+homeOrigins[p].y*c;
        r.rect(x,y,c*6,c*6,COLORS[p]);
        r.outline(x,y,c*6,c*6,gridWidth,BOARD_LINE);

        const float innerX=x+c;
        const float innerY=y+c;
        r.rect(innerX,innerY,c*4,c*4,BOARD_WHITE);
        r.outline(innerX,innerY,c*4,c*4,homeBorder,BOARD_LINE);

        for(uint32_t token=0;token<4;token++) {
            const Point center=yard(p,token);
            const float padX=l+(center.x-.5f)*c;
            const float padY=t+(center.y-.5f)*c;
            r.rect(padX,padY,c,c,COLORS[p]);
            r.outline(padX,padY,c,c,gridWidth,BOARD_LINE);
        }
    }

    for(const Point& square:TRACK) {
        const float x=l+square.x*c;
        const float y=t+square.y*c;
        r.rect(x,y,c,c,BOARD_WHITE);
        r.outline(x,y,c,c,gridWidth,BOARD_LINE);
    }

    for(uint32_t p=0;p<4;p++) {
        for(uint32_t i=0;i<6;i++) {
            const Point square=LANES[p][i];
            const float x=l+square.x*c;
            const float y=t+square.y*c;
            r.rect(x,y,c,c,COLORS[p]);
            r.outline(x,y,c,c,gridWidth,BOARD_LINE);
        }
    }

    const Point center{l+c*7.5f,t+c*7.5f};
    const Point topLeft{l+c*6,t+c*6};
    const Point topRight{l+c*9,t+c*6};
    const Point bottomRight{l+c*9,t+c*9};
    const Point bottomLeft{l+c*6,t+c*9};

    r.triangle(topLeft,topRight,center,COLORS[1]);
    r.triangle(topRight,bottomRight,center,COLORS[2]);
    r.triangle(bottomRight,bottomLeft,center,COLORS[3]);
    r.triangle(bottomLeft,topLeft,center,COLORS[0]);

    drawSegment(r,topLeft,center,gridWidth,BOARD_LINE);
    drawSegment(r,topRight,center,gridWidth,BOARD_LINE);
    drawSegment(r,bottomRight,center,gridWidth,BOARD_LINE);
    drawSegment(r,bottomLeft,center,gridWidth,BOARD_LINE);
    r.outline(l+c*6,t+c*6,c*3,c*3,gridWidth,BOARD_LINE);
    r.outline(l,t,c*15,c*15,homeBorder,BOARD_LINE);

    const float arrowSize=c*.55f;
    drawArrow(r,{l+c*.5f,t+c*7.5f},{1,0},arrowSize,BOARD_LINE);
    drawArrow(r,{l+c*14.5f,t+c*7.5f},{-1,0},arrowSize,BOARD_LINE);
    drawArrow(r,{l+c*7.5f,t+c*.5f},{0,1},arrowSize,BOARD_LINE);
    drawArrow(r,{l+c*7.5f,t+c*14.5f},{0,-1},arrowSize,BOARD_LINE);

    const float cornerArrow=c*.43f;
    drawArrow(r,{l+c*5.82f,t+c*5.82f},{-1,-1},cornerArrow,BOARD_LINE);
    drawArrow(r,{l+c*9.18f,t+c*5.82f},{1,-1},cornerArrow,BOARD_LINE);
    drawArrow(r,{l+c*9.18f,t+c*9.18f},{1,1},cornerArrow,BOARD_LINE);
    drawArrow(r,{l+c*5.82f,t+c*9.18f},{-1,1},cornerArrow,BOARD_LINE);

    for(uint32_t p=0;p<s.player_count;p++) {
        for(uint32_t k=0;k<4;k++) {
            float animatedProgress=static_cast<float>(s.token_progress[p*4u+k]);
            TokenMotion& motion=animations.tokens[p][k];
            if(motion.active) {
                const float duration=static_cast<float>(std::max<int64_t>(1,motion.duration.count()));
                const float elapsed=static_cast<float>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(now-motion.started).count());
                const float progress=clampUnit(elapsed/duration);
                if(progress>=1.0f) {
                    animatedProgress=motion.to;
                    motion.active=false;
                } else {
                    animatedProgress=motion.from+(motion.to-motion.from)*easeInOutCubic(progress);
                }
            }

            const Point token=tokenPositionAtProgress(p,k,b,animatedProgress);
            const float radius=c*.265f;
            if(p==s.current_player && (s.legal_mask&(1u<<k))) {
                r.circle(token.x,token.y,radius*1.48f,GOLD);
                r.circle(token.x,token.y,radius*1.20f,BOARD_WHITE);
            }
            r.circle(token.x+1,token.y+c*.05f,radius,{0,0,0,.25f});
            r.circle(token.x,token.y,radius,COLORS[p]);
            r.circle(token.x,token.y,radius*.76f,blend(COLORS[p],BOARD_WHITE,.20f));
            r.circle(token.x-radius*.18f,token.y-radius*.18f,radius*.18f,{1,1,1,.9f},12);
        }
    }
}

static void drawGame(Renderer& r,const MlSnapshot& s,GameAnimations& animations,
                     AnimationClock::time_point now) {
    Layout b=layoutFor(r); float w=r.width();
    r.text("MASTER LUDO",18,26,2.5f,CREAM);
    r.button(menuRect(r),"MENU",PANEL,CREAM,1.8f);
    drawBoard(r,s,b,animations,now);
    float py=b.top+b.side+16,ph=std::max(158.0f,r.height()-py-22);
    r.rect(14,py,w-28,ph,PANEL);
    uint32_t p=std::min(s.current_player,3u);
    r.circle(34,py+27,8,COLORS[p]);
    r.text(std::string(NAMES[p])+" PLAYER",52,py+18,1.95f,CREAM);
    r.text("HOME "+std::to_string(s.finished_count[p])+"/4",w-125,py+18,1.55f,MUTED);

    if(s.phase==0) {
        r.text("ROLL THE DICE",22,py+51,1.8f,MUTED);
        r.button(rollRect(r,b),"ROLL DICE",COLORS[p],CREAM,2.7f);
    } else if(s.phase==1) {
        r.text("TAP A HIGHLIGHTED TOKEN",22,py+51,1.55f,MUTED);
        r.button(rollRect(r,b),"PICK TOKEN",blend(PANEL,CREAM,.14f),CREAM,2.4f);
        if(s.dice>0) {
            int shownDice=s.dice;
            float pop=1.0f;
            if(animations.diceActive) {
                const float elapsed=static_cast<float>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(now-animations.diceStarted).count());
                const float t=clampUnit(elapsed/460.0f);
                if(t<1.0f) {
                    shownDice=static_cast<int>(elapsed/52.0f)%6+1;
                    pop=1.0f+0.18f*std::sin(t*3.14159265f);
                } else {
                    animations.diceActive=false;
                }
            }
            const float radius=17.0f*pop;
            r.circle(35,py+120,radius,CREAM);
            r.text(std::to_string(shownDice),35-3.0f*pop,py+111-3.0f*pop,2.4f*pop,BG);
        }
    } else {
        int winner=std::max(0,s.winner);
        r.text("WINNER "+std::string(NAMES[winner]),22,py+51,1.8f,GOLD);
        r.button(rollRect(r,b),"NEW GAME",COLORS[p],CREAM,2.6f);
    }
    r.text("SAFE STARS PROTECT TOKENS",22,py+ph-20,1.3f,MUTED);
}

static uint32_t randomRoll(uint32_t& seed) {
    seed^=seed<<13; seed^=seed>>17; seed^=seed<<5;
    if(seed==0) seed=0x91e10da5u;
    return seed%6u+1u;
}
static void resetGame(MlGame*& game,uint32_t players) {
    if(game) ml_game_destroy(game);
    game=ml_game_new(players);
}
static int pickToken(const MlSnapshot& s,const Layout& b,float x,float y) {
    float radius=b.cell*.49f;
    for(uint32_t k=0;k<4;k++) if(s.legal_mask&(1u<<k)) {
        Point q=tokenPosition(s,s.current_player,k,b);
        float dx=x-q.x,dy=y-q.y;
        if(dx*dx+dy*dy<=radius*radius) return static_cast<int>(k);
    }
    return -1;
}
static void touch(float x,float y,Renderer& r,MlGame*& game,bool& menu,
                  uint32_t& players,uint32_t& rng,GameAnimations& animations,
                  SceneTransition& transition) {
    const auto now=AnimationClock::now();
    if(transition.active && now-transition.started<std::chrono::milliseconds(280)) return;
    if(anyGameAnimationActive(animations,now)) return;

    if(menu) {
        float w=r.width(),h=r.height(),gap=10,bw=(w-56-2*gap)/3,oy=h*.53f;
        for(uint32_t i=0;i<3;i++) if(hit({28+i*(bw+gap),oy,bw,60},x,y)) { players=i+2; return; }
        if(hit({w*.16f,h*.67f,w*.68f,68},x,y)) {
            resetGame(game,players);
            menu=false;
            beginSceneTransition(transition,1.0f,now);
        }
        return;
    }
    if(!game) { menu=true; return; }
    if(hit(menuRect(r),x,y)) {
        ml_game_destroy(game);
        game=nullptr;
        menu=true;
        beginSceneTransition(transition,-1.0f,now);
        return;
    }
    MlSnapshot s{}; if(ml_game_snapshot(game,&s)!=0) return;
    Layout b=layoutFor(r);
    if(s.phase==0 && hit(rollRect(r,b),x,y)) {
        (void)ml_game_roll(game,randomRoll(rng));
        if(ml_game_snapshot(game,&s)==0 && s.phase==1 &&
           s.legal_mask && (s.legal_mask&(s.legal_mask-1u))==0) {
            uint32_t k=0; while(k<4 && !(s.legal_mask&(1u<<k))) ++k;
            if(k<4) (void)ml_game_move(game,k);
        }
    } else if(s.phase==1) {
        int k=pickToken(s,b,x,y); if(k>=0) (void)ml_game_move(game,static_cast<uint32_t>(k));
    } else if(s.phase==2 && hit(rollRect(r,b),x,y)) resetGame(game,players);
}

struct NativeState {
    std::mutex mutex;
    std::condition_variable condition;
    ANativeWindow* window=nullptr;
    AInputQueue* input=nullptr;
    AInputQueue* attached=nullptr;
    bool running=true;
    bool resumed=true;
    std::thread worker;
};

static void inputEvents(AInputQueue* q,Renderer& r,MlGame*& game,bool& menu,
                        uint32_t& players,uint32_t& rng,GameAnimations& animations,
                        SceneTransition& transition) {
    if(!q) return;
    AInputEvent* event=nullptr;
    while(AInputQueue_getEvent(q,&event)>=0) {
        if(AInputQueue_preDispatchEvent(q,event)) continue;
        int handled=0;
        if(AInputEvent_getType(event)==AINPUT_EVENT_TYPE_MOTION &&
           (AMotionEvent_getAction(event)&AMOTION_EVENT_ACTION_MASK)==AMOTION_EVENT_ACTION_DOWN) {
            touch(AMotionEvent_getX(event,0),AMotionEvent_getY(event,0),r,game,menu,
                  players,rng,animations,transition);
            handled=1;
        }
        AInputQueue_finishEvent(q,event,handled);
    }
}

static void renderThread(NativeState* s) {
    ALooper* looper=ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
    AInputQueue* attached=nullptr;
    Renderer renderer;
    MlGame* game=nullptr;
    bool menu=true;
    uint32_t players=4;
    uint32_t rng=static_cast<uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count())^0xAC17B231u;
    GameAnimations animations{};
    SceneTransition transition{};
    MlSnapshot previousSnapshot{};
    bool hasPreviousSnapshot=false;

    for(;;) {
        ANativeWindow* window=nullptr;
        AInputQueue* wanted=nullptr;
        bool running=false,resumed=false;
        {
            std::lock_guard<std::mutex> lock(s->mutex);
            running=s->running; resumed=s->resumed;
            window=s->window; wanted=s->input;
            if(window) ANativeWindow_acquire(window);
        }
        if(!running) { if(window) ANativeWindow_release(window); break; }

        if(wanted!=attached) {
            if(attached) AInputQueue_detachLooper(attached);
            attached=wanted;
            if(attached&&looper) AInputQueue_attachLooper(attached,looper,LOOPER_INPUT,nullptr,nullptr);
            {
                std::lock_guard<std::mutex> lock(s->mutex);
                s->attached=attached;
            }
            s->condition.notify_all();
        }

        if(!window||!resumed) {
            if(window) ANativeWindow_release(window);
            if(looper) ALooper_pollOnce(50,nullptr,nullptr,nullptr);
            else std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        bool ok=renderer.setWindow(window);
        ANativeWindow_release(window);
        if(attached&&looper) {
            (void)ALooper_pollOnce(0,nullptr,nullptr,nullptr);
            inputEvents(attached,renderer,game,menu,players,rng,animations,transition);
        }
        if(ok&&renderer.ready()) {
            renderer.begin();
            const auto now=AnimationClock::now();
            if(menu) {
                hasPreviousSnapshot=false;
                animations=GameAnimations{};
            }

            if(transition.active) {
                const float elapsed=static_cast<float>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(now-transition.started).count());
                const float t=clampUnit(elapsed/280.0f);
                if(t>=1.0f) {
                    transition.active=false;
                    renderer.resetSceneTransform();
                } else {
                    const float eased=easeOutCubic(t);
                    const float travel=std::min(84.0f,static_cast<float>(renderer.width())*.15f);
                    renderer.setSceneTransform(transition.direction*(1.0f-eased)*travel,eased);
                }
            }

            if(menu) {
                drawMenu(renderer,players);
            } else if(game) {
                MlSnapshot snapshot{};
                if(ml_game_snapshot(game,&snapshot)==0) {
                    if(hasPreviousSnapshot) updateGameAnimations(animations,previousSnapshot,snapshot,now);
                    previousSnapshot=snapshot;
                    hasPreviousSnapshot=true;
                    drawGame(renderer,snapshot,animations,now);
                } else {
                    menu=true;
                    hasPreviousSnapshot=false;
                }
            } else {
                menu=true;
                hasPreviousSnapshot=false;
            }
            renderer.resetSceneTransform();
            renderer.finish();
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    }

    renderer.shutdown();
    if(attached) {
        AInputQueue_detachLooper(attached);
        std::lock_guard<std::mutex> lock(s->mutex);
        s->attached=nullptr;
        s->condition.notify_all();
    }
    if(game) ml_game_destroy(game);
}

static NativeState* getState(ANativeActivity* activity) {
    return static_cast<NativeState*>(activity->instance);
}
static void onResume(ANativeActivity* a) {
    auto* s=getState(a); if(!s) return;
    { std::lock_guard<std::mutex> l(s->mutex); s->resumed=true; }
    s->condition.notify_all();
}
static void onPause(ANativeActivity* a) {
    auto* s=getState(a); if(!s) return;
    { std::lock_guard<std::mutex> l(s->mutex); s->resumed=false; }
    s->condition.notify_all();
}
static void onWindowCreated(ANativeActivity* a,ANativeWindow* w) {
    auto* s=getState(a); if(!s) return;
    if(w) ANativeWindow_acquire(w);
    ANativeWindow* old=nullptr;
    { std::lock_guard<std::mutex> l(s->mutex); old=s->window; s->window=w; }
    if(old) ANativeWindow_release(old);
    s->condition.notify_all();
}
static void onWindowDestroyed(ANativeActivity* a,ANativeWindow* w) {
    auto* s=getState(a); if(!s) return;
    ANativeWindow* old=nullptr;
    { std::lock_guard<std::mutex> l(s->mutex); if(s->window==w){old=s->window;s->window=nullptr;} }
    if(old) ANativeWindow_release(old);
    s->condition.notify_all();
}
static void onInputCreated(ANativeActivity* a,AInputQueue* q) {
    auto* s=getState(a); if(!s) return;
    { std::lock_guard<std::mutex> l(s->mutex); s->input=q; }
    s->condition.notify_all();
}
static void onInputDestroyed(ANativeActivity* a,AInputQueue* q) {
    auto* s=getState(a); if(!s) return;
    std::unique_lock<std::mutex> l(s->mutex);
    if(s->input==q) s->input=nullptr;
    s->condition.notify_all();
    s->condition.wait_for(l,std::chrono::seconds(2),[s,q]{return s->attached!=q;});
}
static void onDestroy(ANativeActivity* a) {
    auto* s=getState(a); if(!s) return;
    {
        std::lock_guard<std::mutex> l(s->mutex);
        s->running=false;
        s->input=nullptr;
    }
    s->condition.notify_all();
    if(s->worker.joinable()) s->worker.join();
    ANativeWindow* w=nullptr;
    { std::lock_guard<std::mutex> l(s->mutex); w=s->window; s->window=nullptr; }
    if(w) ANativeWindow_release(w);
    a->instance=nullptr;
    delete s;
}

extern "C" __attribute__((visibility("default")))
void ANativeActivity_onCreate(ANativeActivity* activity,void*,size_t) {
    if(!activity||!activity->callbacks) return;
    auto* s=new NativeState();
    activity->instance=s;
    activity->callbacks->onResume=onResume;
    activity->callbacks->onPause=onPause;
    activity->callbacks->onNativeWindowCreated=onWindowCreated;
    activity->callbacks->onNativeWindowDestroyed=onWindowDestroyed;
    activity->callbacks->onInputQueueCreated=onInputCreated;
    activity->callbacks->onInputQueueDestroyed=onInputDestroyed;
    activity->callbacks->onDestroy=onDestroy;
    s->worker=std::thread(renderThread,s);
    LOGI("Master Ludo native activity created");
}
