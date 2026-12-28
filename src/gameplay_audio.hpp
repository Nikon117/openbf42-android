// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vehicle_audio.hpp"
#include "scene.hpp"
#include "vehicle_model.hpp"
#include "animation_state.hpp"
#include <optional>
#include <unordered_map>
#include <vector>
namespace bf {
class ObjectSoundRuntimeDirectories;
struct SoldierSoundProfile {
    float stand=1.5f;
    // Run, walk, swim, crouch, crawl, ladder, injury; authored in SoldierSound.inc.
    std::array<float,7> frequency={.37f,.66f,.66f,.66f,.66f,.66f,0};
    std::array<float,7> randomFrequency={.025f,.04f,.025f,.025f,.025f,.025f,0};
    std::map<uint32_t,unsigned> materials;
    // The original triggers have stable one-based positions. Preserve
    // empty slots in short profiles and retain all appended mod sounds.
    static constexpr size_t stockSlots=26,voiceSlot=23;
    std::vector<std::string> performances=std::vector<std::string>(stockSlots);
    bool setTiming(const std::string& command,const std::string& argument);
    void setMaterial(uint32_t id,const std::string& name);
    static SoldierSoundProfile load(Vfs&);
};
struct SoldierSoundSelection {
    unsigned trigger=0;
    std::string performance;
    // Empty means Performance::play() (all patches), not silence.
    std::vector<unsigned> patches;
    bool stopFalling=false;
};
// SoldierSound::update trigger 26 uses timer 8 and a strict three-second threshold.
bool originalSoldierRefillSoundDue(float& elapsed);
class SoldierSoundState {
    SoldierSoundProfile profile;
    std::array<float,10> timers{};
    std::array<float,7> thresholds{};
    unsigned previous=0,material=0;
    bool canJump=true,jumping=false,contacted=false;
public:
    explicit SoldierSoundState(SoldierSoundProfile p):profile(std::move(p)){}
    // Exact BFSoldier callback gate, before obstacle handling.
    void contact(uint32_t material,float normalY,bool swimming);
    std::optional<SoldierSoundSelection> update(float dt,unsigned trigger,const AnimationRandom&);
    unsigned materialPatch() const{return material;}
};
struct GameplaySoundLayer {
    SoundLayer sound;
    float randomPitchLow=0,randomPitchHigh=0;
    unsigned randomPlay=0;
    bool volumeTrigger=false,finishSample=false;
    V3 relativePosition={0,0,0};
};
struct GameplaySoundPatch {
    std::vector<GameplaySoundLayer> layers;
    bool randomPlay=false;
    bool repeatedByInclude=false; // No authored Load between parent and child newPatch.
};
struct GameplaySoundPerformance {std::vector<GameplaySoundPatch> patches;bool localized=false;};
// SoundScriptCommand::execute returns after a failed original command lookup.
// Such retained diagnostics do not invalidate an otherwise loaded performance.
bool originalSoundCommandDiagnostic(const std::string&);
// HIGH/44kHz explicit profile, matching the existing native engine output.
// Assets stay in Vfs; the native PCM adapter remains distinct from old hardware.
class GameplaySoundBank {
    std::map<std::string,std::shared_ptr<const SoundSample>> samples;
    bool bindRecording(Vfs&,SoundLayer&);
    void parse(Vfs&,const std::string& script,const std::string& language,GameplaySoundPerformance&,
        const ObjectSoundRuntimeDirectories* directories=nullptr);
public:
    std::map<std::string,GameplaySoundPerformance> performances;
    std::vector<std::string> issues;
    std::vector<std::string> missingIncludes;
    void load(Vfs&,const std::string& script,const std::string& language,const std::string& performanceKey={});
    void loadWeapon(Vfs&,const std::string& script);
    // Ordered object construction retains an SSC template before opening its WAVs.
    bool parseObjectTemplate(Vfs&,const std::string& script,GameplaySoundPerformance&,
        const ObjectSoundRuntimeDirectories* directories=nullptr);
    GameplaySoundPerformance instantiate(Vfs&,const GameplaySoundPerformance&);
    void loadSoldier(Vfs&,const SoldierSoundProfile&,const std::string& language);
};
// Audio projection of authored Armor damage-effect graphs. A selected silent
// threshold is retained, because it replaces the previous attached effect.
struct EffectSoundPlacement {
    std::string effect,performance;
    M4 relative=matrix_identity_float4x4;
};
struct ArmorSoundSelection {
    std::optional<int> key;
    std::vector<EffectSoundPlacement> sounds;
};
class VehicleEffectSounds {
    std::map<std::string,std::map<int,std::vector<EffectSoundPlacement>>> armor;
    std::map<std::string,std::vector<EffectSoundPlacement>> effects;
    std::map<uint32_t,std::pair<uint32_t,uint32_t>> materialGroups;
    std::map<std::pair<uint32_t,uint32_t>,std::map<float,std::string>> collisionCells;
public:
    std::vector<std::string> issues;
    static VehicleEffectSounds load(Vfs&,const VehicleModels&,GameplaySoundBank&,
        const std::vector<uint32_t>& additionalAttackMaterials={},
        const std::vector<std::string>& additionalEffects={});
    ArmorSoundSelection select(const VehicleNode&,float hp,int lastDamageMaterial=-1,bool water=false) const;
    const std::vector<EffectSoundPlacement>& effect(const std::string&) const;
    // Shared material selection for visual and audio consumers. Empty means
    // the retail matrix selects no effect, including unknown-material fallback.
    std::string collisionTemplate(uint32_t attacker,uint32_t defender,float angle) const;
    std::vector<std::string> collisionTemplateNames(uint32_t attacker) const;
    const std::vector<EffectSoundPlacement>& collision(uint32_t attacker,uint32_t defender,float angle) const;
};
M4 collisionEffectTransform(V3 worldPoint,V3 normal);
SoundControls collisionEffectControls(V3 velocity,V3 normal);
struct GameplaySoundEvent {
    uint64_t owner=0;
    std::string performance;
    V3 position={0,0,0};
    std::vector<unsigned> patches;
    SoundControls controls;
    bool stop=false;
    std::optional<M4> pose; // Original attached-object transform, for SSC relativePosition.
    bool attachToListener=false;
    bool continuous=false; // SoundObject::play on an already-playing engine patch.
    // Linked patches share a button lifetime. A tail event is finite even
    // when the recording was also authored for continuous playback.
    // An impact has no persistent emitter to send a later stop. Preserve
    // timed loops with their own end, and otherwise finish the recording.
    // A Detached stop retires an owner while finite layers finish in place.
    enum class Playback {Authored,WhileHeld,Once,Detached} playback=Playback::Authored;
};
struct BoundSoundSource {M4 pose;std::optional<V3> velocity;};
using BoundSoundLookup=std::function<std::optional<BoundSoundSource>(uint64_t)>;
class GameplaySoundScene {
    struct Voice {double cursor=0;bool active=false,started=false,finished=false,finishAfterSample=false;float left=0,right=0,pitch=1,randomPitch=0,pitchClock=0;SoundMixGain gain;};
    struct Patch {
        uint64_t owner;std::string performance;unsigned index;
        V3 position;SoundControls controls;std::optional<M4> pose;
        bool enabled=true,looping=false,attachToListener=false;
        std::vector<Voice> voices;std::vector<unsigned> selected;
        std::optional<V3> engineVelocity;V3 previousVelocity={0,0,0};
        GameplaySoundEvent::Playback playback=GameplaySoundEvent::Playback::Authored;
        // A trigger release belongs to the firearm, an owner stop also
        // cancels finite recordings when the emitter is torn down.
        enum class Stop {Owner,Trigger,Linked,Retire} stop=Stop::Owner;
        bool previousShot=false;
        bool attackPending=false;
        size_t nextForOwner=SIZE_MAX;
        bool detached()const{
            return playback==GameplaySoundEvent::Playback::Detached||playback==GameplaySoundEvent::Playback::Once;
        }
        bool finiteTail(const SoundLayer& s)const{
            return stop==Stop::Retire&&!s.release&&(!s.loop||s.fadesOut(SoundEnvelope::Source::Time));
        }
        bool repeats(const SoundLayer& s)const{
            if(!s.loop||playback==GameplaySoundEvent::Playback::Once)return false;
            if(playback==GameplaySoundEvent::Playback::Detached)return s.fadesOut(SoundEnvelope::Source::Time);
            // Linked firing groups may finish the current sample on release.
            return controls.release<0||finiteTail(s)||s.repeatsAfterStop();
        }
    };
    GameplaySoundBank bank;
    std::vector<Patch> patches;
    // Stable numeric links survive vector reallocation. Global mixing and
    // random selection still visit the original insertion order.
    std::unordered_map<uint64_t,size_t> owners;
    size_t firstPatch(uint64_t owner)const{
        const auto i=owners.find(owner);
        return i==owners.end()?SIZE_MAX:i->second;
    }
    void indexPatch(size_t);
    void reindex();
    template<class F> void forOwner(uint64_t owner,F&& visit){
        for(size_t i=firstPatch(owner);i!=SIZE_MAX;i=patches[i].nextForOwner)visit(patches[i]);
    }
    AnimationRandom random;
    SoundVolumeProfile volumes;
    float clock=0;
    bool attacksPending=false;
public:
    GameplaySoundScene(GameplaySoundBank,const AnimationRandom&,SoundVolumeProfile={});
    void installPerformance(const std::string&,GameplaySoundPerformance);
    void replacePerformance(const std::string&,GameplaySoundPerformance);
    void erasePerformance(const std::string&,uint64_t owner);
    void event(const GameplaySoundEvent&);
    void sampleEngine(uint64_t owner,const std::string& performance,const EngineSoundInput&);
    void remove(uint64_t owner);
    void modifier0(uint64_t owner,float value);
    void modifier1(uint64_t owner,float value);
    void move(uint64_t owner,V3 position);
    void move(uint64_t owner,M4 pose,std::optional<bool> listener=std::nullopt);
    void move(uint64_t owner,M4 pose,V3 velocity);
    void update(float dt,M4 listener,const BoundSoundLookup& source={});
    // Adds into existing stereo output, preserving the engine mixer.
    void mix(float* interleavedStereo,size_t frames,uint32_t sampleRate);
    void reset();
    size_t activeVoices() const;
    std::vector<SoundVoiceSnapshot> audibleSources() const;
    size_t residentPatches() const{return patches.size();}
    const GameplaySoundBank& definition() const{return bank;}
};
}
