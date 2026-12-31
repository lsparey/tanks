#include "scene/RunningGear.h"
#include "scene/TrackSlip.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <glm/gtc/matrix_transform.hpp>

void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}
bool close(glm::mat4 a,glm::mat4 b,float tolerance=1e-4f) {
    for (int i=0;i<4;++i) for (int j=0;j<4;++j)
        if (std::abs(a[i][j]-b[i][j])>tolerance) return false;
    return true;
}
void checkTrackClearance(const ModelLoader::Result& model,const RunningGear::Rig& rig,const RunningGear::Rig::Phases& at={}) {
    struct Bounds { glm::vec3 low{1000},high{-1000}; };
    std::map<std::string,Bounds> bounds;
    std::map<float,float> hullUnderside; // longitudinal station -> lowest hull vertex
    for (const auto& part : model.parts) for (const auto& v : part.vertices) {
        auto& b=bounds[part.meshName];
        b.low=glm::min(b.low,v.position); b.high=glm::max(b.high,v.position);
        if (part.meshName=="upper_hull") {
            auto [it,added]=hullUnderside.emplace(v.position.z,v.position.y);
            if (!added) it->second=std::min(it->second,v.position.y);
        }
    }
    // Sweep a full belt circuit, including phases between authored shoes.
    // Check imported geometry so regeneration cannot silently reintroduce
    // intersections, and retain the same path used by animated raster/RT.
    for (unsigned side=0;side<2;++side) {
        std::string prefix=side ? "right_" : "left_";
        const auto path=rig.shaped(side,at);
        for (int step=0;step<2048;++step) {
            auto frame=path.frame(step*path.perimeter/2048,rig.trackX[side]);
            Bounds shoe;
            for (const auto& v : rig.batches[0].mesh.vertices) {
                auto p=glm::vec3(frame*glm::vec4(v.position,1));
                shoe.low=glm::min(shoe.low,p); shoe.high=glm::max(shoe.high,p);
                auto next=hullUnderside.upper_bound(p.z);
                if (next!=hullUnderside.begin() && next!=hullUnderside.end()) {
                    auto previous=std::prev(next);
                    float t=(p.z-previous->first)/(next->first-previous->first);
                    float underside=glm::mix(previous->second,next->second,t);
                    require(p.y+.01f<underside,"Moving shoes clear upper hull shoulders");
                }
            }
            for (const auto& end : {"front_","rear_"}) {
                const auto& fender=bounds.at(prefix+end+"fender");
                if (shoe.high.z>=fender.low.z && shoe.low.z<=fender.high.z)
                    require(shoe.high.y+.01f<fender.low.y,"Moving shoes clear fender undersides");
                const auto& flap=bounds.at(prefix+end+"mudflap");
                require(shoe.high.z+.005f<flap.low.z || shoe.low.z-.005f>flap.high.z ||
                        shoe.high.y+.005f<flap.low.y,"Mud flaps clear the full track turn");
            }
        }
        float skirtOutside=std::max(std::abs(bounds.at(prefix+"skirt_3").low.x),
                                    std::abs(bounds.at(prefix+"skirt_3").high.x));
        for (const auto& [name,b] : bounds) {
            if (name.starts_with(prefix) && name.find("hub")!=std::string::npos)
                require(std::max(std::abs(b.low.x),std::abs(b.high.x))+.015f<skirtOutside,
                        "Wheel hubs are recessed behind the outer skirt surface");
        }
    }
}
int main() {
    auto model=ModelLoader::load(std::string(ASSET_ROOT)+"/assets/models/challenger2.obj");
    auto rig=RunningGear::extract(model);
    checkTrackClearance(model,rig);
    require(rig.batches.size()==5,"Five instanced gear draws");
    require(rig.movingNames.size()==178,"128 shoes, 48 wheel components and 2 belts removed from static meshes");
    auto initial=rig.transforms(glm::mat4(1));
    size_t count=0;
    for (const auto& batch : initial) count+=batch.size();
    require(count==160,"160 matching raster/ray instances");
    // At rest every shared shoe must reconstruct the authored geometry,
    // including the mirrored side and shoes rounding the raised ends.
    for (size_t side=0;side<2;++side) for (size_t i=0;i<64;++i) {
        auto name=std::string(side ? "right_" : "left_")+"shoe_"+(i<10 ? "0" : "")+std::to_string(i);
        const ModelLoader::Part* authored=nullptr;
        for (const auto& part : model.parts) if (part.meshName==name) authored=&part;
        require(authored!=nullptr,"Authored shoe exists");
        for (size_t k=0;k<rig.batches[0].authored;++k) {
            const auto& v=rig.batches[0].mesh.vertices[k];
            auto p=glm::vec3(initial[0][side*64+i]*glm::vec4(v.position,1));
            float nearest=1000;
            for (const auto& a : authored->vertices) nearest=std::min(nearest,glm::length(p-a.position));
            require(nearest<2e-4f,"Shared shoe fits authored belt at rest");
        }
    }
    for (unsigned s=0;s<2;++s) {
        const auto& path=rig.paths[s];
        require(path.perimeter>8 && path.perimeter<10,"Authored belt perimeter");
        require(close(path.frame(-.02,0),path.frame(path.perimeter-.02,0)),"Reverse wraps around seam");
        require(close(path.frame(.02,0),path.frame(path.perimeter+.02,0)),"Forward wraps around seam");
        for (int i=0;i<100;++i) {
            auto m=path.frame(i*path.perimeter/100,0);
            require(std::abs(glm::determinant(glm::mat3(m))-1)<1e-4f,"Shoe frames are proper rotations");
        }
    }
    // Wheels over rough ground, up to the limits of their travel.
    for (int pattern=0;pattern<64;++pattern) {
        RunningGear::Rig::Phases rough;
        rough.slack=.035f;
        for (int w=0;w<6;++w) rough.lift[0][w]=rough.lift[1][w]=((pattern>>w)&1 ? 1.f : -1.f)*RunningGear::Rig::kTravel;
        checkTrackClearance(model,rig,rough);
        const auto path=rig.shaped(1,rough);
        require(std::abs(path.perimeter/rig.paths[1].perimeter-1)<.03,"Even then the track hardly stretches");
        auto placed=rig.transforms(glm::mat4(1),rough);
        for (size_t w=0;w<6;++w) {
            const auto& home=rig.batches[1].placements[6+w];
            const glm::vec3 centre(placed[1][6+w][3]);
            require(std::abs(centre.y-home.centre.y-rough.lift[1][w])<1e-5f && close(placed[1][6+w],placed[2][6+w]),"Tyre and disc rise together");
            float under=1000,over=1000;
            for (size_t i=0;i<path.points.size();++i) for (int k=0;k<4;++k) {
                const glm::vec2 p=glm::mix(path.points[i],path.points[(i+1)%path.points.size()],k*.25f);
                const float away=glm::length(p-glm::vec2(centre.z,centre.y))-home.radius;
                (p.y<centre.y ? under : over)=std::min(p.y<centre.y ? under : over,away);
            }
            require(under>.015f && under<.05f,"The belt stays under every wheel");
            require(over>.04f,"And its top clears them");
        }
        for (size_t w=0;w<4;++w) require(close(placed[3][w],initial[3][w]),"Idlers and sprockets stay put");
    }
    {
        RunningGear::Rig::Phases bump,level;
        bump.slack=level.slack=.035f;
        bump.lift[1][2]=.03f;
        require(std::abs(rig.shaped(1,bump).perimeter-rig.paths[1].perimeter-(rig.shaped(1,level).perimeter-rig.paths[1].perimeter))<.002,
                "The top run gives up what a bump takes");
        auto from=rig.transforms(glm::mat4(1),level),to=rig.transforms(glm::mat4(1),bump);
        require(from[0][0]==to[0][0] && from[1][0]==to[1][0],"One track does not move the other");
    }
    // On the long lower run, forward drive moves a shoe backward relative
    // to the hull; rotating wheel contact points have the same sign.
    const auto& path=rig.paths[0];
    auto bottom=path.frame(1,0),back=path.frame(.99,0);
    require(back[3].z < bottom[3].z,"Bottom shoes oppose forward hull travel");
    auto wheelContact=glm::rotate(glm::mat4(1),.01f,glm::vec3(1,0,0))*glm::vec4(0,-.222f,0,1);
    require(wheelContact.z<0,"Forward wheels roll, not skate");
    rig.advance(.5,0);
    require(std::abs(rig.phases.road[0]-rig.phases.road[1])<1e-6,"Straight travel spins both sides equally");
    rig.advance(-.5,0);
    auto restored=rig.transforms(glm::mat4(1));
    for (size_t i=0;i<initial.size();++i) for (size_t j=0;j<initial[i].size();++j)
        require(close(initial[i][j],restored[i][j]),"Reverse retraces all animation phases");
    require(RunningGear::signedTravel(0,.2,rig.trackX[0])>0 &&
            RunningGear::signedTravel(0,.2,rig.trackX[1])<0,"Pivot produces opposing motion");
    require(RunningGear::signedTravel(1,.2,rig.trackX[0])>
            RunningGear::signedTravel(1,.2,rig.trackX[1]),"Outside track travels farther in turns");
    auto split=rig;
    rig.advance(1.2,.4);
    for (int i=0;i<120;++i) split.advance(.01,.4/120);
    auto one=rig.transforms(glm::mat4(1)),many=split.transforms(glm::mat4(1));
    for (size_t i=0;i<one.size();++i) for (size_t j=0;j<one[i].size();++j)
        require(close(one[i][j],many[i][j]),"Animation is distance-driven, not render-FPS driven");
    rig.advance(0,0);
    auto idle=rig.transforms(glm::mat4(1));
    for (size_t i=0;i<one.size();++i) for (size_t j=0;j<one[i].size();++j)
        require(close(one[i][j],idle[i][j]),"Stationary gear stays stationary");
    auto hull=glm::translate(glm::mat4(1),glm::vec3(3,4,5))*
              glm::rotate(glm::mat4(1),.3f,glm::vec3(0,0,1));
    auto world=rig.transforms(hull);
    require(close(world[0][0],hull*one[0][0]),"Gear follows suspended hull transform");
    // Rolling forward, a shoe on the ground stays put and one on top goes twice as far.
    const auto last=rig.phases;
    rig.advance(.02,0);
    auto from=rig.transforms(glm::mat4(1),last),to=rig.transforms(glm::translate(glm::mat4(1),glm::vec3(0,0,.02f)));
    float least=1,most=0;
    for (size_t j=0;j<from[0].size();++j) {
        const float moved=glm::length(glm::vec3(to[0][j][3]-from[0][j][3]));
        least=std::min(least,moved); most=std::max(most,moved);
    }
    require(least<1e-4f && std::abs(most-.04f)<1e-3f,"Last frame's gear gives each shoe its real motion");
    {
        // A slipping track runs on while its tank stands still, and the other does not.
        auto held=rig,rolled=rig;
        held.advance(0,0,{.3,0});
        rolled.advance(.3,0);
        require(std::abs(held.phases.belt[0]-rolled.phases.belt[0])<1e-9 && held.phases.belt[1]==rig.phases.belt[1],"Slip turns one track only");
        using namespace TrackSlip;
        for (float demand : {-1.f,-.4f,.4f,1.f})
            for (float going : {0.f,2.f,7.f})
                require(speed({demand,going,7.5f,.3f*(demand<0 ? -1.f : 1.f),false,0})==0,"Good grip never slips, even pulling away uphill");
        require(speed({1,0,7.5f,.62f,false,0})>3 && speed({-1,0,4.5f,-.62f,false,0})<-3,"Too steep to climb, forwards or backwards");
        require(speed({1,0,7.5f,-.62f,false,0})==0,"Not downhill");
        require(speed({1,0,7.5f,0,true,0})>3 && speed({0,0,7.5f,0,true,0})==0,"Pushing on a tree, but not leaning on it");
        require(speed({1,7.5f,7.5f,0,false,1})==0 && speed({1,1,7.5f,0,false,1})>.5f,"A little in deep water, until it is up to speed");
        float now=0;
        for (int i=0;i<120;++i) now=follow(now,2,1/120.f);
        require(now>1.9f && now<=2,"It takes hold within a second");
    }
    for (int i=0;i<1000;++i) rig.advance(10000,-123);
    for (unsigned s=0;s<2;++s) {
        require(rig.phases.belt[s]>=0 && rig.phases.belt[s]<rig.paths[s].perimeter,"Long-run bounded belt phase");
        require(std::isfinite(rig.phases.road[s]),"Long-run finite wheel angle");
    }
    auto plain=model;
    std::erase_if(plain.parts,[](const auto& part) { return part.meshName.ends_with("_track_belt"); });
    require(!RunningGear::extract(plain).enabled(),"A model without named running gear is left rigid");
    std::erase_if(model.parts,[](const auto& part) { return part.meshName=="left_wheel_hub_2"; });
    bool failed=false;
    try { RunningGear::extract(model); } catch (const std::runtime_error&) { failed=true; }
    require(failed,"Incomplete named rigs fail instead of losing geometry");
}
