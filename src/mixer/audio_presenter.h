#pragma once
// Presentation state machine. Port is a test seam, not another audio backend.
#include "mixer_view.h"
#include <cstdint>
#include <map>
#include <optional>
#include <limits>

namespace mixer_live {
enum class Kind { Volume, Mute, Output };
enum class Phase { Idle, Queued, Sent, Confirmed, Failed, Unconfirmed };
inline const char* phaseName(Phase p) {
    switch(p){case Phase::Queued:return "A enviar";case Phase::Sent:return "A confirmar";
        case Phase::Confirmed:return "Confirmado";case Phase::Failed:return "Falhou";
        case Phase::Unconfirmed:return "Não confirmado";default:return "Confirmado";}
}
struct Endpoint { std::string key,name,label; uint32_t index=0; double volume=0; bool muted=false,stream=false; };
struct Snapshot { std::vector<Endpoint> outputs,streams; std::string defaultName; };
struct Request { Kind kind; Endpoint target; int value=0; std::string outputName; };
struct Port {
    virtual ~Port()=default;
    virtual void tick()=0;
    virtual bool ready() const=0;
    virtual bool busy() const=0;
    virtual bool changed()=0;
    virtual std::string error() const=0;
    virtual Snapshot snapshot() const=0;
    virtual bool send(const Request&)=0;
};
struct Record {
    Request request{};
    Phase phase=Phase::Idle;
    std::optional<int> intended,sent,confirmed;
    uint64_t sequence=0;
    std::string error;
};
inline std::string safeLabel(const std::string& source) {
    std::string s;
    for(unsigned char ch:source){if(s.size()>=160)break;s+=ch<32||ch==127?' ':static_cast<char>(ch);}
    // Remove an incomplete trailing UTF-8 sequence at the byte limit.
    if(s.size()<source.size()){
        std::size_t start=s.size();while(start>0 && (static_cast<unsigned char>(s[start-1])&0xc0)==0x80)--start;
        if(start>0 && static_cast<unsigned char>(s[start-1])>=0xc0)s.resize(start-1);
    }
    return s.empty()?"Fluxo de áudio":s;
}
class Presenter {
    Port& port;
    Snapshot observed;
    std::map<std::string,Record> records;
    std::map<std::string,uint64_t> generation;
    std::map<std::string,std::string> viewKeys;
    struct Flight { std::string key; Request request; uint64_t sequence; int64_t started; };
    std::optional<Flight> flight;
    uint64_t sequence=0,epoch=1,nextGeneration=0,sentCount=0;
    int64_t nextSend=0;
    bool online=false,hadSnapshot=false,viewChanged=true,cancelled=false;
    std::string gestureUi,gestureKey;
    uint32_t gestureIndex=0;
    static int percent(double v){return std::isfinite(v)?std::clamp(static_cast<int>(std::lround(std::clamp(v,0.0,1.0)*100)),0,100):0;}
    static std::string rk(Kind kind,const std::string& key){return std::to_string(static_cast<int>(kind))+"|"+key;}
    const Endpoint* find(const std::string& key) const {
        for(const auto& e:observed.outputs)if(e.key==key)return &e;
        for(const auto& e:observed.streams)if(e.key==key)return &e;
        return nullptr;
    }
    const Endpoint* master() const {for(const auto& e:observed.outputs)if(e.name==observed.defaultName)return &e;return nullptr;}
    std::string resolve(const std::string& ui) const {
        if(ui==gestureUi && !gestureKey.empty())return gestureKey;
        if(ui=="master")return master()?master()->key:"";
        auto it=viewKeys.find(ui);return it==viewKeys.end()?"":it->second;
    }
    void failTarget(const std::string& key,const std::string& message) {
        for(auto& pair:records)if(pair.second.request.target.key==key && pair.second.phase==Phase::Queued){pair.second.phase=Phase::Failed;pair.second.error=message;}
    }
    void stopGesture() {if(!gestureUi.empty()){failTarget(gestureKey,"Destino alterado durante o gesto");gestureUi.clear();gestureKey.clear();cancelled=true;viewChanged=true;}}
    void disconnect() {
        for(auto& pair:records){auto& r=pair.second;if(r.phase==Phase::Queued||r.phase==Phase::Sent){r.phase=r.phase==Phase::Sent?Phase::Unconfirmed:Phase::Failed;r.error="Ligação perdida; não repetir automaticamente";}}
        flight.reset();stopGesture();observed={};viewKeys.clear();generation.clear();online=false;hadSnapshot=false;++epoch;viewChanged=true;
    }
    void updateSnapshot() {
        auto fresh=port.snapshot();
        for(const auto& e:observed.streams){
            const bool exists=std::any_of(fresh.streams.begin(),fresh.streams.end(),[&](const auto& n){return n.key==e.key;});
            if(!exists){generation.erase(e.key);failTarget(e.key,"Fluxo removido");}
        }
        observed=std::move(fresh);
        for(auto it=records.begin();it!=records.end();){
            if(!find(it->second.request.target.key)&&(!flight||flight->key!=it->first))it=records.erase(it);else ++it;
        }
        for(const auto& e:observed.streams)if(!generation.count(e.key))generation[e.key]=++nextGeneration;
        for(auto& pair:records)if(pair.second.phase==Phase::Queued){const auto* target=find(pair.second.request.target.key);if(!target||target->index!=pair.second.request.target.index){pair.second.phase=Phase::Failed;pair.second.error="Destino indisponível ou substituído";}}
        if(!gestureUi.empty() && (!find(gestureKey)||find(gestureKey)->index!=gestureIndex||(gestureUi=="master" && (!master()||master()->key!=gestureKey))))stopGesture();
        viewKeys.clear();
        for(const auto& e:observed.streams)viewKeys["stream:"+std::to_string(epoch)+":"+std::to_string(generation[e.key])+":"+std::to_string(e.index)]=e.key;
        hadSnapshot=true;viewChanged=true;
    }
    int actual(const Request& req) const {
        const auto* e=find(req.target.key);if(!e||e->index!=req.target.index)return -1;
        if(req.kind==Kind::Output)return observed.defaultName==req.outputName?1:0;
        return req.kind==Kind::Mute?(e->muted?1:0):percent(e->volume);
    }
    bool enqueue(Kind kind,const std::string& key,int value,const std::string& name="") {
        if(!online||!hadSnapshot)return false;
        const auto* e=find(key);if(!e)return false;
        auto& r=records[kind==Kind::Output?"2|default":rk(kind,key)];
        // A duplicate motion at the same percentage doesn't resurrect a failed/uncertain write.
        if(r.intended && *r.intended==value && r.request.target.key==key && r.request.outputName==name && (r.phase==Phase::Queued||r.phase==Phase::Sent))return true;
        r.request={kind,*e,value,name};r.intended=value;r.sequence=++sequence;r.phase=Phase::Queued;r.error.clear();viewChanged=true;
        return true;
    }
    void overlay(mixer_view::AudioSessionView& s,const std::string& key) const {
        for(Kind kind:{Kind::Volume,Kind::Mute}){
            auto it=records.find(rk(kind,key));if(it==records.end())continue;const auto& r=it->second;
            if((r.phase==Phase::Queued||r.phase==Phase::Sent||(kind==Kind::Volume&&gestureKey==key&&r.phase==Phase::Confirmed))&&r.intended){if(kind==Kind::Volume)s.volume=*r.intended;else s.muted=*r.intended!=0;}
        }
    }
public:
    explicit Presenter(Port& p):port(p){}
    const std::map<std::string,Record>& diagnostics()const{return records;}
    bool available()const{return online&&hadSnapshot;}
    bool hasFlight()const{return flight.has_value();}
    uint64_t sends()const{return sentCount;}
    bool takeChanged(){bool v=viewChanged;viewChanged=false;return v;}
    bool takeCancel(){bool v=cancelled;cancelled=false;return v;}
    bool beginGesture(const std::string& ui){
        const auto key=resolve(ui);if(!online||!find(key))return false;
        gestureUi=ui;gestureKey=key;gestureIndex=find(key)->index;return true;
    }
    void endGesture(){if(!gestureUi.empty())viewChanged=true;gestureUi.clear();gestureKey.clear();}
    bool volume(const std::string& ui,int value){return enqueue(Kind::Volume,resolve(ui),std::clamp(value,0,100));}
    bool mute(const std::string& ui,bool value){return enqueue(Kind::Mute,resolve(ui),value?1:0);}
    bool select(const std::string& name){for(const auto& e:observed.outputs)if(e.name==name)return enqueue(Kind::Output,e.key,1,name);return false;}
    void tick(int64_t now){
        port.tick();const bool change=port.changed();
        if(!port.ready()){
            if(online||flight)disconnect();
            if(change)viewChanged=true;
            return;
        }
        online=true;
        if(!port.busy()&&(change||!hadSnapshot||flight))updateSnapshot();
        if(flight && now-flight->started>=3500){
            auto& r=records.at(flight->key);r.phase=Phase::Unconfirmed;r.error="Timeout; resultado incerto";flight.reset();stopGesture();viewChanged=true;
        }
        if(flight && !port.busy()){
            const auto f=*flight;auto& r=records.at(f.key);int value=actual(f.request);
            r.confirmed=value>=0?std::optional<int>(value):std::nullopt;
            bool resolved=true;
            if(r.phase==Phase::Failed||r.phase==Phase::Unconfirmed){
                // An ACK for an older write must not resurrect an intention
                // explicitly cancelled when the master/destination changed.
            }else if(!port.error().empty()||value<0){
                r.phase=Phase::Failed;r.error=port.error().empty()?"Destino não confirmado pelo servidor":port.error();
            }else if(value!=f.request.value){
                // Accepted operations may become visible after the first read.
                // Wait for a subscribed update, with the original deadline;
                // never resend or claim failure merely for a stale snapshot.
                resolved=false;
            }else r.phase=r.sequence==f.sequence?Phase::Confirmed:Phase::Queued;
            if(resolved)flight.reset();
            viewChanged=true;
        }
        if(flight||port.busy()||!hadSnapshot||now<nextSend)return;
        Record* next=nullptr;std::string key;
        for(auto& pair:records)if(pair.second.phase==Phase::Queued && (!next||pair.second.sequence<next->sequence)){next=&pair.second;key=pair.first;}
        if(!next)return;
        const auto* target=find(next->request.target.key);
        if(!target||target->index!=next->request.target.index){next->phase=Phase::Failed;next->error="Destino removido ou substituído";viewChanged=true;return;}
        next->request.target=*target;
        if(!port.send(next->request)){next->phase=Phase::Failed;next->error=port.error().empty()?"Pedido não enviado":port.error();viewChanged=true;return;}
        ++sentCount;next->sent=next->request.value;next->phase=Phase::Sent;
        flight=Flight{key,next->request,next->sequence,now};nextSend=now+50;viewChanged=true;
    }
    int waitMs(int64_t now)const{
        if(flight||port.busy())return 100;
        for(const auto& pair:records)if(pair.second.phase==Phase::Queued)return static_cast<int>(std::clamp<int64_t>(nextSend-now,1,100));
        return 500;
    }
    mixer_view::ViewState view()const{
        mixer_view::ViewState s;s.sessions.clear();s.outputs.clear();s.master.available=false;s.master.volume=0;s.master.muted=false;
        if(!available())return s;
        s.selectedOutput=observed.defaultName;
        for(const auto& e:observed.outputs)s.outputs.push_back({e.name,safeLabel(e.label),true});
        if(const auto* e=master()){s.master.volume=percent(e->volume);s.master.muted=e->muted;s.master.available=true;overlay(s.master,e->key);}
        for(const auto& pair:viewKeys){const auto* e=find(pair.second);if(!e)continue;
            mixer_view::AudioSessionView v{pair.first,safeLabel(e->label),percent(e->volume),e->muted,true,0};overlay(v,e->key);s.sessions.push_back(std::move(v));}
        return s;
    }
    std::string detail(const std::string& ui)const{
        if(!available())return port.error().empty()?"A ligar ao serviço de áudio…":port.error();
        const auto key=resolve(ui);const auto* e=find(key);if(!e)return "Nenhuma saída predefinida";
        const Record* chosen=nullptr;
        for(Kind kind:{Kind::Volume,Kind::Mute}){auto it=records.find(rk(kind,key));if(it!=records.end()&&(!chosen||it->second.sequence>chosen->sequence))chosen=&it->second;}
        std::string result=std::to_string(percent(e->volume))+"% confirmado";
        if(chosen && chosen->phase!=Phase::Confirmed){result+=" · "+std::string(phaseName(chosen->phase));if(!chosen->error.empty())result+=" · "+safeLabel(chosen->error);}
        if(e->volume>1.0)result+=" · acima do limite visual";
        return result;
    }
    std::string serviceDetail()const{
        if(!available())return port.error().empty()?"A ligar ao serviço de áudio…":port.error();
        for(const auto& pair:records)if(pair.second.request.kind==Kind::Output && pair.second.phase!=Phase::Confirmed)
            return std::string("Saída: ")+phaseName(pair.second.phase)+(pair.second.error.empty()?"":" · "+safeLabel(pair.second.error));
        return observed.outputs.empty()?"Serviço ligado · nenhuma saída":"Áudio do sistema · PipeWire / PulseAudio";
    }
};
} // namespace mixer_live
