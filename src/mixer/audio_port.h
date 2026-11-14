#pragma once
// Thin binding to the byte-identical AUDIO-006 client. No second backend.
#include "audio_presenter.h"
#include "../ui/audio_client.h"
namespace mixer_live {
class AudioPort final:public Port {
    nigor_audio::Client client;
public:
    void tick()override{client.tick();}
    bool ready()const override{return client.ready();}
    bool busy()const override{return client.busy();}
    bool changed()override{return client.takeChanged();}
    std::string error()const override{return client.error;}
    Snapshot snapshot()const override{
        Snapshot s;s.defaultName=client.defaultName;
        for(const auto& e:client.outputs)s.outputs.push_back({"output/"+e.name,e.name,e.label,e.id,nigor_audio::level(e.volume),e.muted,false});
        for(const auto& e:client.streams)s.streams.push_back({"stream/"+std::to_string(e.id),"",e.label,e.id,nigor_audio::level(e.volume),e.muted,true});
        return s;
    }
    bool send(const Request& r)override{
        if(r.kind==Kind::Volume)return client.setVolume(r.target.index,r.target.stream,r.value/100.0);
        if(r.kind==Kind::Mute)return client.setMute(r.target.index,r.target.stream,r.value!=0);
        return client.selectOutput(r.outputName);
    }
    void wait(int fd,int timeout){client.wait(fd,timeout);}
};
}
