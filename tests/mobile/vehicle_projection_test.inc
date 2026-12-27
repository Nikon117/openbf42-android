// SPDX-License-Identifier: GPL-3.0-or-later
// Paired with tools/vehicle_lab/fixture.py. Exercise Android through its
// production declaration and physical graph readers, without any game data.
static void checkModelProjection(const char* archive){
    const std::string prefix="bf1942/levels/matrix";
    for(bool single:{false,true}){
        Vfs files;files.mount(archive);files.levelScriptMode={single?LevelScriptMode::Role::Single:LevelScriptMode::Role::ClientServer,2};
        const auto mode=ConquestCatalog::loadScript(files,prefix,"Conquest.con",true);
        auto views=VehicleModels::load(files,prefix,"Conquest",mode,true);
        demand(views.vehicles.size()==4&&views.absentSpawnTemplates.empty(),"Incorrect executed spawn program");
        for(size_t n=0;n<4;++n){
            const auto& m=views.vehicles[n];
            demand(m.world.columns[3].x==float(n*30+10),"Changed mode placement order");
            vehicle_audit::verify(m,views);
        }
        const auto& a=views.vehicles[0];
        const auto& b=views.vehicles[1];
        demand(a.name=="first"&&b.name=="second"&&a.nodes.size()==5&&b.nodes.size()==5,"Missing child or shared declaration");
        auto at=[](const auto& m,const char* key){return m.nodes.at(m.find(key)).relative.columns[3].xyz;};
        demand(simd::all(at(a,"lower")==V3{8,9,10})&&simd::all(at(b,"upper")==V3{11,12,13})&&
               simd::all(at(a,"mirror")==V3{9,8,7}),"Wrong active child index or rejected overwrite");
        const auto& global=a.nodes.at(a.find("lower")).model;
        demand(simd_distance(global.columns[3].xyz,V3{11,9,-6})<.0001f,"Incorrect local rotation composition");
        demand(simd_equal(a.nodes.at(a.find("upper")).relative,placementTransform(V3{11,12,13},V3{31,9,-4})),
               "Explicit rotation index changed");
        const auto& c=views.vehicles[2];
        demand(c.name=="chosen"&&c.nodes.size()==4&&at(c,"lower").x==(single?1:2),"Role or branch leaked");
        demand(simd::all(at(c,"mirror")==V3{22,23,24})&&simd::all(at(c,"upper")==V3{6,7,8}),
               "Relative run, include, or condition recovery failed");
        demand(simd_equal(c.nodes.at(c.find("mirror")).relative,placementTransform(V3{22,23,24},V3{-5.004f,-5.384f,-5.384f})),
               "Vector stream extraction changed");
        demand(simd::all(at(views.vehicles.back(),"lower")==V3{5,4,3}),"Lost level override");
        auto spawns=SoldierSpawnCatalog::load(files,prefix,views,"Conquest");
        demand(spawns.points.size()==1&&spawns.groups.at(3).team==2&&
               simd::all(spawns.points.front().authoredWorld.columns[3].xyz==V3{30,0,40}),"Wrong soldier spawn sequence");
        auto scene=Scene::load(files,prefix,nullptr);
        demand(scene.objects.size()==5&&scene.objects[1].name=="carrier"&&scene.objects[2].name=="lower"&&
               simd::all(scene.objects[2].relative.columns[3].xyz==V3{8,9,10}),"Scenery disagrees with vehicle hierarchy");
    }
    std::vector<std::string> signals;
    AiStartupConsole nested([](const std::string& path)->std::optional<std::string>{
        if(path=="loop.inc")return "include loop\n";
        if(path=="child.con")return "if v_arg1 == host\nmark host\nelse\nmark client\nendif\n";
        if(path=="root.con")return "run child\ninclude loop\nmark end\n";
        return {};
    },[&](const auto& c){signals.push_back(c.args.at(0));return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};});
    demand(nested.run({"root.con",{"client"}})&&signals==std::vector<std::string>{"client","end"}&&
           nested.diagnostics.size()==1&&nested.diagnostics[0].message.find("nesting limit")!=std::string::npos,
           "Recursive include or client boundary leaked");
    std::cout<<"PROJECTION_OK host=1 client=1 roles=2 scenes=2 modePlacements=8 recursion=1"<<std::endl;
}
