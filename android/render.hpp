// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "match.hpp"
#include "environment.hpp"
#include "conquest_flag.hpp"
#include "soldier_kit_model.hpp"
#include "visibility.hpp"
#include "vehicle_view_frame.hpp"
#include <unordered_map>
#include <set>
#include <tuple>
#include <GLES3/gl3.h>
#include <EGL/egl.h>
#include <android/native_window.h>
namespace mobile {
struct Display {
    EGLDisplay d=EGL_NO_DISPLAY;
    EGLSurface s=EGL_NO_SURFACE;
    EGLContext c=EGL_NO_CONTEXT;
    int w=0,h=0;
    void createContext(EGLConfig config);
    void open(ANativeWindow* window);
    ~Display();
};
class Renderer {
    using LightRect=std::array<float,4>; // UV offset and scale in the level atlas.
    static constexpr LightRect bakedRect{0,0,1,1};
    static constexpr LightRect noLightRect{0,0,0,-1};
    struct Batch {
        GLuint v=0,i=0,tex=0,vao=0;
        GLsizei count=0;
        unsigned start=0;
        V3 center{};
        float radius=0,cutoff=-1;
        bool uv2=false;
        bool lit=true,blend=false,twoSided=true,depthWrite=true,additive=false,wide=false,volume=false;
    };
    Match& m;
    GLuint program,white,detail,streamV,streamI,spriteQuads;
    GLuint objectLightmaps=0;
    GLint lightRectUniform=-1,sceneRects=-1;
    LightRect previousLightRect=noLightRect;
    std::map<std::string,LightRect> buildLightmaps();
    GLint model,view,projection,mode,fogRange,fogColor,light,right,up,clock,waterTint,cloudUV;
    GLint poseRange=-1;
    WorldFog fog;
    V2 frameFog{};
    GLint sceneFog=-1,actorFog=-1;
    StandardMeshLighting lighting;
    SkyAppearance sky;
    WaterAppearance water{};
    Batch sea;
    std::vector<Batch> patches;
    // Larger shared pages are possible when the driver supports 32-bit indices.
    struct Slice { unsigned object,first,count; };
    struct Material {
        Batch batch;
        std::string texture;
        std::vector<Slice> slices;
    };
    struct Page {
        GLuint v=0,i=0;
        std::vector<Material> materials;
        std::vector<uint32_t> source,visibleIndices;
        bool changed=true;
    };
    struct ScriptedVisual {
        std::unique_ptr<ScriptedBundlePlayer> player;
        uint32_t activation=0,firstTick=0;
        uint64_t lastFrame=0;
    };
    // The source address distinguishes an LOD, effect or alternate wreck
    // subtree. Identical models on different live objects keep separate clocks.
    std::map<std::tuple<unsigned,uint64_t,const void*>,ScriptedVisual> scripted;
    struct SceneryAnimation {
        const ScriptedBundlePlayer::Properties* binding;
        size_t instances=0;
        std::unique_ptr<ScriptedBundlePlayer> prototype;
        std::vector<ScriptedVisual> prepared;
    };
    std::vector<SceneryAnimation> sceneryAnimations;
    uint64_t visualFrame=0;
    const Mesh* scriptPose(unsigned channel,uint64_t owner,const void* source,
        const Mesh& base,const std::string& skin,const ScriptedBundlePlayer::Properties* binding,
        uint32_t activation,std::optional<uint32_t> age,SceneryAnimation* group=nullptr,size_t placement=0);
    struct Scenery {
        const Mesh* mesh=nullptr;
        const Mesh* animated=nullptr;
        V3 center{};
        float radius=0;
        bool visible=false,merged=false,alpha=false;
        size_t page=0,group=0,animation=0,placement=0,firstPart=0;
        unsigned run=1,firstVertex=0,poseVertices=0;
        LightRect lightRect{};
    };
    struct SceneGroup {
        const Mesh* mesh=nullptr;
        std::vector<M4> poses;
        std::vector<LightRect> lightRects;
    };
    std::vector<SceneGroup> repeated;
    GLuint sceneProgram=0;
    GLint sceneView=-1,sceneProj=-1,sceneModels=-1,sceneMode=-1,sceneRight=-1,sceneUp=-1;
    void drawSceneGroups(float aspect,float fov);
    // Consecutive exterior parts with identical bound geometry. Ordered
    // runs also work after the transparent layer depth sort.
    struct VehicleRun {
        std::array<M4,48> poses;
        Batch batch{};
        GLsizei count=0;
        bool collecting=false;
    } vehicleRun;
    bool vehicleInstancing=true,instanceMatrices=false;
    void flushVehicleRun();
    void drawSingle(const Batch&,const M4&,int,float,const LightRect& rect,const M4* instances=nullptr,
        GLsizei count=1,unsigned firstVertex=0,unsigned poseVertices=0);
    std::vector<Page> pages;
    std::vector<Scenery> scenery;
    // Animated parts keep their own model transforms and lightmap rectangles.
    // A page spans both the solid pass and the later transparent pass.
    struct StreamPage { GLuint vertices=0,indices=0; };
    std::vector<StreamPage> sceneryStreams;
    std::vector<Batch> sceneryParts;
    std::vector<size_t> individualScenery;
    std::vector<uint8_t> sceneVisibility;
    bool wideIndices=false;
    GLuint lastV=0,lastI=0,lastTex=0;
    bool uniformsValid=false,culling=false,blending=false,depthOff=false,adding=false;
    M4 previousModel=matrix_identity_float4x4;
    std::array<float,4> previousMode{};
    void raster(bool cull=false,bool blend=false,bool noDepth=false,bool add=false);
    GLuint fbo=0,scaledColor=0,scaledDepth=0,copyProgram=0,screenV=0;
    int fboWidth=0,fboHeight=0,quality=0,qualityStep=0;
    int targetFps=60;
    float sampleSeconds=0;
    int frameSamples=0;
    bool scaleFailed=false;
    void buildScenery();
    void drawScenery(float aspect,float fov);
    bool prepareTarget(int w,int h,float dt);
    void presentTarget(int w,int h);
    std::map<std::string,GLuint> textures;
    struct VideoTextures;
    std::unique_ptr<VideoTextures> videos;
    void bindMaterialTexture(GLuint);
    std::unordered_map<const MeshPart*,Batch> cached;
    bool vehicleArrays=false;
    GLuint boundVehicleArray=0;
    void bindVehicleArray(GLuint);
    Batch meshMaterial(const MeshPart&,GLuint tex=0);
    void packVertices(const MeshPart&,size_t base=0);
    void packIndices(const MeshPart&,size_t base=0);
    struct BeltCache {
        const VehicleTrackMesh* source=nullptr;
        uint64_t pose=0,vertices=0;
        std::optional<VisualBox> bounds;
        std::vector<Batch> parts;
    };
    struct VehicleDrawNode {
        size_t index,owner;
        const Mesh* mesh;
        const VisualBox* bounds;
        size_t belt;
        bool hiddenDummy,seatedAncestor;
    };
    struct VisiblePart {const VehicleDrawNode* part;M4 pose;};
    struct VehiclePlan {
        const VehicleModel* source=nullptr;
        const VehicleModel* rig=nullptr;
        uint32_t firstTick=0;
        std::vector<VehicleDrawNode> nodes;
        std::vector<BeltCache> belts;
        std::vector<size_t> wrecks,omitted;
        std::vector<VisiblePart> visible;
        bool prepared=false;
    };
    std::vector<VehiclePlan> vehiclePlans;
    struct VehicleRange {size_t first,last;};
    std::vector<VehicleRange> vehicleRanges;
    FrameWorkers::Batch prepareVehicleFrame();
    void prepareExterior(size_t);
    size_t distanceLevel(size_t,const VehicleDistanceRender&)const;
    void buildVehiclePlan(VehiclePlan&,size_t);
    void releaseVehiclePlan(VehiclePlan&);
    const Mesh* findVehicleMesh(const std::string&) const;
    void prepareBelt(BeltCache&);
    std::vector<std::unique_ptr<ConquestFlagModel>> flags;
    struct CaptureModels {std::unique_ptr<ConquestFlagModel> base,flag;};
    std::vector<CaptureModels> captureModels;
    std::map<std::string,std::unique_ptr<SoldierKitVisualModel>> worn;
    std::map<std::string,std::unique_ptr<HandheldModel>> botItems;
    std::map<std::string,std::unique_ptr<AnimatedBundleModel>> canopies;
    std::map<std::string,Mesh> canopyAttachments;
    struct InstanceBatch {Batch batch;bool skinned=false;std::vector<GLint> roots;GLuint vao=0;};
    std::map<std::pair<const void*,size_t>,size_t> instanceIndex;
    std::vector<InstanceBatch> instanceBatches;
    std::vector<size_t> opaqueOrder;
    std::vector<std::pair<size_t,GLint>> alphaOrder;
    std::vector<M4> bonePalette;
    GLuint actorProgram=0,boneTexture=0,handTexture=0;
    // First person bindings can be rebuilt on spawn. Key their GPU data
    // by the actual assets, never by the address of a previous life.
    std::set<std::tuple<std::string,std::string,std::string>> handBindings;
    const SkeletalPose* lastSkeleton=nullptr;
    GLint lastSkeletonBase=-1;
    bool handPass=false,extraGpu=true;
    GLint actorView=-1,actorProjection=-1,actorMode=-1,actorBase=-1;
    bool instancing=true,sceneInstancing=true;
    void openActors();
    bool queueActor(const Mesh&,M4,V3,const SkinnedMesh* skin=nullptr,const SkeletalPose* skeleton=nullptr,const void* binding=nullptr);
    void drawActors(float aspect,float fov);
    bool vehiclePass=false,sceneryPass=false,particleMeshPass=false;
    struct VehicleLayer {const MeshPart* part;M4 pose;float depth;bool dynamic;float nearPlane;bool eyeSpace;const Batch* prepared;};
    std::vector<VehicleLayer> vehicleLayers;
    struct LayerIndex {
        float depth;
        uint32_t ordinal;
        bool operator<(const LayerIndex& other)const{
            return depth>other.depth||(depth==other.depth&&ordinal<other.ordinal);
        }
    };
    std::vector<LayerIndex> layerOrder;
    size_t layerBlock=0;
    FrameWorkers::Batch prepareLayers();
    void drawVehicleLayers();
    struct Panel {
        const Mesh* mesh=nullptr;
        M4 sample=matrix_identity_float4x4,pose=matrix_identity_float4x4;
        float x=0,y=0;
        VehicleViewFrame frame;
        bool queued=false;
    };
    struct PanelTexture {GLuint id=0;bool coverage=false;};
    std::map<std::string,PanelTexture> panelTextures;
    struct PanelSurface {Batch batch;V3 center{};};
    struct PanelLayer {const Panel* panel;const MeshPart* part;const Batch* batch;};
    std::map<const MeshPart*,PanelSurface> panelBatches;
    std::vector<Panel> panels;
    std::vector<PanelLayer> panelLayers;
    std::vector<LayerIndex> panelOrder;
    struct OwnPart {
        const Mesh* mesh;
        M4 pose;
        V3 scale;
        bool cabin,foliage,dynamic;
        size_t node=SIZE_MAX;
        const std::vector<Batch>* prepared=nullptr;
    };
    std::vector<OwnPart> ownParts;
    size_t panelChecks=0;
    static constexpr float sceneNear=.05f;
    float currentNear=sceneNear;
    bool eyeSpace=false;
    M4 eyeMotion=matrix_identity_float4x4;
    void setVehicleEyeSpace(bool);
    void setVehicleNear(float);
    void drawOwnParts();
    bool queuePanel(const Mesh&,M4,V3,bool);
    const PanelSurface& panelBatch(const MeshPart&);
    void drawPanels();
    ViewVolume volume;
    std::unordered_map<const Mesh*,VisualBox> geometryBoxes;
    size_t submittedParts=0;
    std::vector<unsigned> vehicleDraws;
    std::vector<MountedTracers::Draw> tracerDraws;
    void attachments(const VehicleWeaponState&,const M4&,unsigned pass);
    void parachute(const SoldierPreview&,const SoldierBodyVisualModel&,bool firstPerson);
    void occupant(SoldierPreview&,const SoldierBodyVisualModel&,const SoldierInventory*,bool local);
    std::vector<float> stream;
    std::vector<uint16_t> indices;
    struct ActorDraw {Batch batch;M4 pose;};
    std::vector<ActorDraw> actorDraws;
    std::vector<float> actorVertices;
    std::vector<uint16_t> actorIndices;
    bool collectingActors=false;
    void collectActor(const MeshPart&,const M4&);
    void flushActors();
    V3 eye;
    M4 camera;
    float seconds=0,far=500,tanY=0,tanX=0;
    GLuint texture(const std::string&,size_t* budget=nullptr);
    Batch upload(const MeshPart&,bool dynamic,GLuint tex=0);
    bool visible(V3,float)const;
    void draw(const Batch&,const M4&,int kind=0,float fadeInverseSquared=0,const LightRect& rect=bakedRect);
    void mesh(const Mesh&,M4,V3 scale={1,1,1},bool dynamic=false,int kind=0,const std::vector<Batch>* prepared=nullptr);
    void buildGround();
    void vehicles(int height);
    void people();
    std::map<uint64_t,V3> engineOrigins;
    void fillEngineStreams(std::vector<ParticleSprite>&);
    struct MuzzleProfile {
        const Mesh* mesh=nullptr;
        V3 point{},axis{};
        float radius=0;
    } muzzleProfile;
    float muzzleScale(const ParticleMeshVisual&,const GeometryBounds&,float lensScale);
    void particlePass(float aspect,int viewportHeight);
    void firstPerson();
public:
    Renderer(Match&,const Progress&);
    ~Renderer();
    unsigned terrainCalls=0,terrainCells=0;
    unsigned panelDraws=0,panelSides=0,panelMasks=0;
    bool hasActorGpu()const{return actorProgram!=0;}
    void enableActorGpu(bool enabled){instancing=enabled;}
    void enableSceneGpu(bool enabled){sceneInstancing=enabled;}
    void enableVehicleGpu(bool enabled){vehicleInstancing=enabled;}
    size_t vehicleInstances=0,vehicleCalls=0;
    void enableExtraGpu(bool enabled){extraGpu=enabled;}
    size_t actorInstances=0,actorCalls=0,distantSprites=0;
    size_t handVertices=0,savedMatrices=0;
    // Counts for first-person, local third-person, remote actors and vehicles.
    std::array<unsigned,4> attachmentDraws{};
    size_t sceneInstances=0,sceneCalls=0;
    const auto& visibleTracers()const{return tracerDraws;}
    unsigned vehiclePartsDrawn(size_t index) const {return vehicleDraws.at(index);}
    void setQuality(int value,int fps=60){
        if(quality!=value||targetFps!=fps){
            quality=value;targetFps=fps;qualityStep=0;sampleSeconds=0;frameSamples=0;
        }
    }
    void render(int width,int height,float dt,FrameWorkers::Batch animation={});
    void warmDeployment(const std::vector<SpawnMenuGroup>& groups,int selected);
private:
    // Only immutable match-catalogue parts may be referenced directly.
    // The selected kit, a vehicle instance and animated belts can change.
    struct PendingUpload {std::string texture;const MeshPart* rigid=nullptr;};
    std::vector<PendingUpload> warmQueue;
    int warmGroup=-1,warmTeam=-1;
    size_t warmBudget=0;
    // Each renderer owns a dedicated EGL context. Destroy it after the renderer.
};
}
