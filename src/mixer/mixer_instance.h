#pragma once
// One mixer per user, X server/screen and live/demo mode. The kernel lock is
// authority; no persisted PID is trusted and the lock file is never unlinked.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/random.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include "../ui/mixer_anchor.h"

namespace mixer_instance {
class Instance {
    int lockFd=-1;
    Window mailbox=None;
    Atom show=None;
    Atom positionedShow=None;
    bool send(Display* d,Window owner,const mixer_anchor::Anchor* anchor) const {
        XEvent e{};e.xclient.type=ClientMessage;e.xclient.window=owner;
        e.xclient.message_type=anchor?positionedShow:show;e.xclient.format=32;
        if(anchor)mixer_anchor::encode(e.xclient,*anchor);
        return XSendEvent(d,owner,False,NoEventMask,&e)!=0;
    }
    static bool privateDirectory(int fd) {
        struct stat s{};
        return fd>=0 && fstat(fd,&s)==0 && S_ISDIR(s.st_mode) &&
               s.st_uid==geteuid() && (s.st_mode&0777)==0700;
    }
    static std::string serverToken(Display* d, Window root) {
        const std::string name="_NIGOR_MIXER_SERVER_"+std::to_string(geteuid());
        Atom property=XInternAtom(d,name.c_str(),False),type=None;
        int format=0;unsigned long count=0,after=0;unsigned char* data=nullptr;
        // Serializes token creation on this server, including DISPLAY aliases.
        // Never hold the server grab during filesystem operations or waiting.
        XGrabServer(d);
        int result=XGetWindowProperty(d,root,property,0,4,False,AnyPropertyType,
                                      &type,&format,&count,&after,&data);
        unsigned char token[16]{};bool valid=result==Success;
        if(valid && type==None) {
            std::size_t got=0;
            while(got<sizeof token) {
                ssize_t n=getrandom(token+got,sizeof token-got,0);
                if(n<0 && errno==EINTR)continue;
                if(n<=0){valid=false;break;}
                got+=static_cast<std::size_t>(n);
            }
            if(valid)XChangeProperty(d,root,property,XA_STRING,8,PropModeReplace,token,16);
        } else {
            valid=valid && type==XA_STRING && format==8 && count==16 && after==0 && data;
            if(valid)for(std::size_t i=0;i<sizeof token;++i)token[i]=data[i];
        }
        if(data)XFree(data);
        XUngrabServer(d);XFlush(d);
        if(!valid)return {};
        const char* hex="0123456789abcdef";std::string text;
        for(unsigned char c:token){text+=hex[c>>4];text+=hex[c&15];}
        return text;
    }
    bool openLock(const std::string& name) {
        const char* runtime=getenv("XDG_RUNTIME_DIR");
        std::string base=runtime&&*runtime?runtime:"/tmp/nigor-mixer-"+std::to_string(geteuid());
        if(base.empty()||base[0]!='/')return false;
        if((!runtime||!*runtime) && mkdir(base.c_str(),0700)!=0 && errno!=EEXIST)return false;
        int parent=open(base.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        if(!privateDirectory(parent)){if(parent>=0)close(parent);return false;}
        if(mkdirat(parent,"nigor-mixer",0700)!=0 && errno!=EEXIST){close(parent);return false;}
        int dir=openat(parent,"nigor-mixer",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);close(parent);
        if(!privateDirectory(dir)){if(dir>=0)close(dir);return false;}
        lockFd=openat(dir,name.c_str(),O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
        struct stat s{},path{};
        bool valid=lockFd>=0 && fstat(lockFd,&s)==0 &&
            fstatat(dir,name.c_str(),&path,AT_SYMLINK_NOFOLLOW)==0 &&
            S_ISREG(s.st_mode) && s.st_uid==geteuid() && s.st_nlink==1 &&
            (s.st_mode&0777)==0600 && s.st_dev==path.st_dev && s.st_ino==path.st_ino;
        close(dir);return valid;
    }
public:
    enum class Result { Primary, Forwarded, Failed };
    Instance()=default;
    Instance(const Instance&)=delete;
    Instance& operator=(const Instance&)=delete;
    ~Instance(){if(lockFd>=0)close(lockFd);}
    Result acquire(Display* d,bool demo,const mixer_anchor::Anchor* anchor=nullptr) {
        if(anchor&&!anchor->valid())return Result::Failed;
        const Window root=DefaultRootWindow(d);
        const std::string token=serverToken(d,root);
        if(token.empty())return Result::Failed;
        const std::string scope=token+"-"+std::to_string(DefaultScreen(d))+(demo?"-demo":"-live");
        if(!openLock(scope+".lock"))return Result::Failed;
        const std::string selectionName="_NIGOR_MIXER_OWNER_"+scope;
        Atom selection=XInternAtom(d,selectionName.c_str(),False);
        show=XInternAtom(d,"_NIGOR_MIXER_SHOW",False);
        positionedShow=XInternAtom(d,"_NIGOR_MIXER_SHOW_ANCHORED_V1",False);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
        for(;;) {
            if(flock(lockFd,LOCK_EX|LOCK_NB)==0) {
                // Publish an event mailbox before fonts/audio initialization.
                // Requests received while the UI is being built stay queued.
                XGrabServer(d);
                const Window existing=XGetSelectionOwner(d,selection);
                if(existing!=None){
                    // The same X session may be launched with another valid
                    // runtime directory. Selection ownership still prevents
                    // stealing its UI, despite the distinct lock pathname.
                    const bool sent=send(d,existing,anchor);
                    XUngrabServer(d);XFlush(d);
                    return sent?Result::Forwarded:Result::Failed;
                }
                mailbox=XCreateWindow(d,root,0,0,1,1,0,0,InputOnly,CopyFromParent,0,nullptr);
                XSetSelectionOwner(d,selection,mailbox,CurrentTime);
                const bool owns=XGetSelectionOwner(d,selection)==mailbox;
                XUngrabServer(d);XFlush(d);
                return owns?Result::Primary:Result::Failed;
            }
            if(errno!=EWOULDBLOCK && errno!=EAGAIN)return Result::Failed;
            // Protect the owner lookup/send from its window disappearing in
            // between. This is a bounded, tiny X transaction, never a wait.
            XGrabServer(d);
            Window owner=XGetSelectionOwner(d,selection);
            if(owner!=None) {
                const bool sent=send(d,owner,anchor);
                XUngrabServer(d);XFlush(d);
                return sent?Result::Forwarded:Result::Failed;
            }
            XUngrabServer(d);XFlush(d);
            if(std::chrono::steady_clock::now()>=deadline)return Result::Failed;
            // Only covers lock->mailbox startup gap. No resident polling loop.
            poll(nullptr,0,100);
        }
    }
    bool activation(const XEvent& e,mixer_anchor::Anchor* anchor=nullptr) const {
        if(e.type!=ClientMessage || e.xclient.window!=mailbox || e.xclient.format!=32)return false;
        if(e.xclient.message_type==show){if(anchor)*anchor={};return true;}
        if(e.xclient.message_type!=positionedShow)return false;
        const auto decoded=mixer_anchor::decode(e.xclient);
        if(!decoded.valid())return false;
        if(anchor)*anchor=decoded;
        return true;
    }
    static void activate(Display* d,Window window) {
        XMapRaised(d,window);
        XEvent e{};e.xclient.type=ClientMessage;e.xclient.window=window;
        e.xclient.message_type=XInternAtom(d,"_NET_ACTIVE_WINDOW",False);
        e.xclient.format=32;e.xclient.data.l[0]=2;e.xclient.data.l[1]=CurrentTime;
        XSendEvent(d,DefaultRootWindow(d),False,SubstructureNotifyMask|SubstructureRedirectMask,&e);
        XFlush(d); // Let the WM apply its normal restore/focus policy.
    }
};
}
