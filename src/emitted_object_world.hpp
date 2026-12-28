// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vehicle_physics.hpp"
#include "object_identity_registry.hpp"
#include "vehicle_damage.hpp"
#include "supply_depot.hpp"
#include <memory>
namespace bf {
struct VehicleWeaponEvent;
class PassiveVehiclePhysics;
class VehicleDynamics;
class VehicleStaticContacts;
class SoldierVehicleContacts;
class Terrain;
class ContactMaterials;
// Emitter's ordinary-object branch. These are independent SimpleObject roots,
// not Particle templates: no randomized Particle lifetime/size/gravity clocks.
struct EmittedObjectDefinition {
    std::string name,mesh;
    V3 scale={1,1,1};
    VehicleRootPhysics::Parameters physics;
    float lifetime=10,fadeStart=8;
    bool fade=true,destroyed=true;
    // Retained original declaration/geometry for collidable ordinary roots.
    // No render-triangle hull or replacement material is constructed.
    bool collision=false,mobile=true;
    std::vector<size_t> effects;
    VehicleModel model;
    std::map<std::string,Mesh> meshes;
    static EmittedObjectDefinition load(const VehicleModel&,const std::map<std::string,Mesh>&);
};
struct EmittedObjectVisual {std::string mesh;M4 world;V3 scale;uint8_t alpha;};
class EmittedObjectWorld {
    struct Object {
        const EmittedObjectDefinition* definition;
        M4 world;
        VehicleRootPhysics body;
        float remaining;
        uint64_t firstEffect=0;
        uint8_t alpha=255;
        bool deathObserved=false,removed=false;
        VehicleModel model;
        std::unique_ptr<PassiveVehiclePhysics> collisionBody;
        ObjectIdentityEntry identity;
        ObjectIdentityRegistry* registry=nullptr;
        void bindIdentity(ObjectIdentityRegistry*);
        ~Object();
    };
    std::vector<std::unique_ptr<Object>> objects;
    const Terrain* terrain=nullptr;
    const ContactMaterials* materials=nullptr;
    VehicleStaticContacts* scenery=nullptr;
    SoldierVehicleContacts* vehicles=nullptr;
    ObjectIdentityRegistry* identities=nullptr;
    uint64_t nextEffect=uint64_t(0xf1)<<56;
    void remove(Object&);
    void present(Object&,bool retiring);
public:
    struct Supply {
        ObjectNode object;
        SupplyDepotState state;
        std::optional<ArmorState> health;
        uint64_t owner=0,gate=0;
        M4 relative=matrix_identity_float4x4;
        float life=-1;
        Supply(const VehicleNode& source,float phase):state(*source.supply,phase){
            object.flags=ObjectNode::rootFlag;
            const auto parameters=ArmorParameters::fromNode(source);
            if(parameters.enabled)health.emplace(parameters);
        }
        bool active()const{return !health||(!health->destroyed&&!health->removed);}
    };
    std::vector<std::unique_ptr<Supply>> supplies;
    std::function<std::unique_ptr<Supply>(const std::string&)> makeSupply;
    std::function<void(const VehicleWeaponEvent&)> presentation;
    std::function<void(const std::string&,M4,V3,V3,unsigned)> spawnVehicle;
    EmittedObjectWorld();
    ~EmittedObjectWorld();
    // Configure before spawning. Disconnect clears registrations before the
    // owning world releases its terrain/cullers; scenes may outlive that world.
    void configureWorld(const Terrain&,const ContactMaterials&,VehicleStaticContacts* =nullptr,SoldierVehicleContacts* =nullptr);
    // Particle scenes and the shared ObjectManager can be bound in either order.
    void bindIdentities(ObjectIdentityRegistry&);
    void disconnectWorld();
    // Definitions remain owned by ParticleScene's retained shared catalogue.
    void spawn(const EmittedObjectDefinition&,M4,V3 positionalSpeed,V3 rotationalSpeed);
    void updateNormal(float seconds);
    // PhysicsNodeManager mobile list is newest first, after all normal updates.
    void integrate(float seconds,float gravity,V3 wind={0,0,0});
    // Standalone provider phases. Live clients merge responseBodies with
    // other roots in the shared manager's actual registration order.
    std::vector<VehicleDynamics*> responseBodies() const;
    void gatherWorld();
    void solveWorld();
    void finishFrame();
    std::vector<EmittedObjectVisual> visuals() const;
    void clear();
    size_t size()const{return objects.size();}
};
}
