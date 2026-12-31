#include "RunningGear.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <glm/gtc/matrix_transform.hpp>

namespace RunningGear {
namespace {
constexpr double tau = 6.2831853071795864769;
struct Bounds {
    glm::vec3 low{1e9f}, high{-1e9f};
    glm::vec3 centre() const { return (low+high)*.5f; }
};
Bounds bounds(const ModelLoader::Part& mesh) {
    Bounds b;
    for (const auto& v : mesh.vertices) {
        b.low = glm::min(b.low,v.position);
        b.high = glm::max(b.high,v.position);
    }
    return b;
}
void append(ModelLoader::Part& out, const ModelLoader::Part& in, const glm::mat4& transform) {
    uint32_t base = static_cast<uint32_t>(out.vertices.size());
    out.materialName = in.materialName;
    for (auto v : in.vertices) {
        v.position = glm::vec3(transform*glm::vec4(v.position,1));
        v.normal = glm::normalize(glm::mat3(transform)*v.normal);
        out.vertices.push_back(v);
    }
    for (auto i : in.indices) out.indices.push_back(base+i);
}
// A plain length of belt behind a shoe, in the shoe's own frame. The belt was modelled in one
// piece, which could not bend.
void appendLink(ModelLoader::Part& out,float width,float length) {
    // A little behind the shoe's face, or its corners would stand out on the turns.
    constexpr float kOuter=.005f,kInner=.038f;
    const glm::vec3 half(width*.5f,(kInner-kOuter)*.5f,length*.5f);
    for (int axis=0;axis<3;++axis) for (float sign : {-1.f,1.f}) {
        glm::vec3 normal(0),u(0),v(0);
        normal[axis]=sign; u[(axis+1)%3]=1; v=glm::cross(normal,u);
        const uint32_t base=static_cast<uint32_t>(out.vertices.size());
        for (glm::vec2 corner : {glm::vec2(-1,-1),glm::vec2(1,-1),glm::vec2(1,1),glm::vec2(-1,1)}) {
            Vertex vertex{};
            vertex.position=(normal+u*corner.x+v*corner.y)*half-glm::vec3(0,(kInner+kOuter)*.5f,0);
            vertex.normal=normal;
            vertex.color=glm::vec3(1);
            vertex.uv=glm::vec2(glm::dot(vertex.position,u),glm::dot(vertex.position,v))*2.f;
            out.vertices.push_back(vertex);
        }
        for (uint32_t i : {0u,1u,2u,0u,2u,3u}) out.indices.push_back(base+i);
    }
}
}

double wrap(double value, double period) {
    double result = std::fmod(value,period);
    return result < 0 ? result+period : result;
}
double signedTravel(double longitudinalTravel, double yawTravel, double localX) {
    // omega(+Y) cross offset(+X) gives longitudinal velocity toward -Z.
    return longitudinalTravel-yawTravel*localX;
}
Path beltPath(const ModelLoader::Part& belt) {
    std::vector<glm::vec2> candidates;
    for (const auto& v : belt.vertices) candidates.emplace_back(v.position.z,v.position.y);
    auto less = [](glm::vec2 a, glm::vec2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); };
    std::sort(candidates.begin(),candidates.end(),less);
    candidates.erase(std::unique(candidates.begin(),candidates.end()),candidates.end());
    auto cross = [](glm::vec2 a,glm::vec2 b,glm::vec2 c) {
        glm::vec2 u=b-a,v=c-a; return static_cast<double>(u.x)*v.y-static_cast<double>(u.y)*v.x;
    };
    std::vector<glm::vec2> lower,upper;
    auto push = [&](auto& chain,glm::vec2 p) {
        while (chain.size() >= 2 && cross(chain[chain.size()-2],chain.back(),p) <= 0)
            chain.pop_back();
        chain.push_back(p);
    };
    for (auto p : candidates) push(lower,p);
    for (auto it=candidates.rbegin();it!=candidates.rend();++it) push(upper,*it);
    if (lower.size()<2 || upper.size()<2) throw std::runtime_error("Degenerate track belt");
    lower.pop_back(); upper.pop_back();
    lower.insert(lower.end(),upper.begin(),upper.end());
    // Enough points along the straights for them to bend.
    std::vector<glm::vec2> points;
    for (size_t i=0;i<lower.size();++i) {
        glm::vec2 a=lower[i],b=lower[(i+1)%lower.size()];
        int pieces=std::max(1,static_cast<int>(glm::length(b-a)/.09f));
        for (int k=0;k<pieces;++k) points.push_back(glm::mix(a,b,static_cast<float>(k)/pieces));
    }
    return closedPath(std::move(points));
}
Path closedPath(std::vector<glm::vec2> points) {
    Path path;
    path.points=std::move(points);
    for (size_t i=0;i<path.points.size();++i) {
        double length=glm::length(path.points[(i+1)%path.points.size()]-path.points[i]);
        path.lengths.push_back(length); path.perimeter+=length;
    }
    return path;
}
glm::mat4 Path::frame(double distance,float x) const {
    distance=wrap(distance,perimeter);
    for (size_t i=0;i<points.size();++i) {
        if (distance <= lengths[i] || i+1 == points.size()) {
            glm::vec2 tangent=(points[(i+1)%points.size()]-points[i])/static_cast<float>(lengths[i]);
            glm::vec2 p=points[i]+tangent*static_cast<float>(distance);
            // Local +Y is the outer normal; +Z is the transverse shoe's
            // length axis. This is a proper rotation, including on the top run.
            return glm::mat4(glm::vec4(1,0,0,0),glm::vec4(0,-tangent.x,tangent.y,0),
                             glm::vec4(0,-tangent.y,-tangent.x,0),glm::vec4(x,p.y,p.x,1));
        }
        distance-=lengths[i];
    }
    return glm::mat4(1);
}

Rig extract(const ModelLoader::Result& model) {
    std::map<std::string,const ModelLoader::Part*> parts;
    for (const auto& part : model.parts) parts[part.meshName]=&part;
    if (!parts.contains("right_track_belt") || !parts.contains("left_track_belt")) return {};
    Rig rig;
    auto get = [&](const std::string& name) -> const ModelLoader::Part& {
        auto it=parts.find(name);
        if (it==parts.end()) throw std::runtime_error("Incomplete running gear: "+name);
        return *it->second;
    };
    rig.batches.resize(5); // shoes, road tyres, road discs/hubs, end tyres, end discs/hubs
    rig.batches[0].shoes=true;
    for (unsigned side=0;side<2;++side) {
        std::string prefix=side ? "right_" : "left_";
        const auto& belt=get(prefix+"track_belt");
        rig.paths[side]=beltPath(belt);
        rig.trackX[side]=bounds(belt).centre().x;
        for (unsigned i=0;i<64;++i) {
            std::string name=prefix+"shoe_"+(i<10 ? "0" : "")+std::to_string(i);
            get(name); rig.movingNames.insert(name);
            double phase=(i+.5)*rig.paths[side].perimeter/64;
            rig.batches[0].placements.push_back({side,{rig.trackX[side],0,0},0,phase});
            if (side==1 && i==0)
                append(rig.batches[0].mesh,get(name),glm::inverse(rig.paths[side].frame(phase,rig.trackX[side])));
        }
        rig.movingNames.insert(prefix+"track_belt");
        if (side==1) {
            rig.batches[0].authored=rig.batches[0].mesh.vertices.size();
            const Bounds b=bounds(belt);
            appendLink(rig.batches[0].mesh,b.high.x-b.low.x,static_cast<float>(rig.paths[side].perimeter/64));
        }
        auto wheel = [&](const std::string& tyre,const std::string& disc,const std::string& hub,size_t batch) {
            Bounds b=bounds(get(prefix+tyre));
            Placement placement{side,b.centre(),(b.high.y-b.low.y)*.5f,0};
            rig.batches[batch].placements.push_back(placement);
            rig.batches[batch+1].placements.push_back(placement);
            for (const auto& suffix : {tyre,disc,hub}) rig.movingNames.insert(prefix+suffix);
            if (side==1 && rig.batches[batch].mesh.vertices.empty()) {
                auto local=glm::translate(glm::mat4(1),-placement.centre);
                append(rig.batches[batch].mesh,get(prefix+tyre),local);
                append(rig.batches[batch+1].mesh,get(prefix+disc),local);
                append(rig.batches[batch+1].mesh,get(prefix+hub),local);
            } else { get(prefix+disc); get(prefix+hub); }
        };
        for (unsigned i=1;i<=6;++i) {
            auto suffix=std::to_string(i);
            wheel("road_wheel_"+suffix,"wheel_disc_"+suffix,"wheel_hub_"+suffix,1);
        }
        for (const auto& kind : {std::string("idler"),std::string("sprocket")})
            wheel(kind,kind+"_disc",kind+"_hub",3);
    }
    return rig;
}

void Rig::advance(double longitudinalTravel,double yawTravel,std::array<double,2> slip) {
    if (!enabled()) return;
    for (unsigned side=0;side<2;++side) {
        double travel=signedTravel(longitudinalTravel,yawTravel,trackX[side])+slip[side];
        // Forward hull travel sends the contacting bottom run backward.
        phases.belt[side]=wrap(phases.belt[side]-travel,paths[side].perimeter);
        phases.road[side]=wrap(phases.road[side]+travel/batches[1].placements.front().radius,tau);
        phases.end[side]=wrap(phases.end[side]+travel/batches[3].placements.front().radius,tau);
    }
}
Path Rig::shaped(unsigned side,const Phases& at) const {
    const Path& flat=paths[side];
    const auto& lift=at.lift[side];
    const bool level=std::all_of(lift.begin(),lift.end(),[](float v) { return v==0; });
    if (level && at.slack==0) return flat;
    // Between its lowest wheels and the raised ones at each end the belt runs straight.
    std::vector<glm::vec2> stations; // (Z, lift)
    float axle=1e9f,front=-1e9f,back=1e9f;
    for (const auto& p : batches[3].placements) {
        if (p.side!=side) continue;
        axle=std::min(axle,p.centre.y);
        const float leaves=p.centre.z+(p.centre.z>0 ? .55f : -.55f)*p.radius;
        stations.push_back({leaves,0});
        front=std::max(front,p.centre.z); back=std::min(back,p.centre.z);
    }
    size_t wheel=0;
    for (const auto& p : batches[1].placements) if (p.side==side) stations.push_back({p.centre.z,lift[wheel++]});
    std::sort(stations.begin(),stations.end(),[](glm::vec2 a,glm::vec2 b) { return a.x<b.x; });
    auto liftAt=[&](float z) {
        for (size_t i=1;i<stations.size();++i) if (z>=stations[i-1].x && z<=stations[i].x)
            return glm::mix(stations[i-1].y,stations[i].y,(z-stations[i-1].x)/(stations[i].x-stations[i-1].x));
        return 0.f;
    };
    std::vector<glm::vec2> points=flat.points;
    for (auto& p : points) if (p.y<axle) p.y+=liftAt(p.x);
    // The top hangs in three spans. It gives up its slack as the wheels take more belt; a
    // shallow curve is longer than its chord by 8/3 of its depth squared over its width.
    constexpr int kSpans=3;
    const float span=(front-back)/kSpans;
    auto spare=[&](float depth) { return kSpans*8.f/3.f*depth*depth/span; };
    double taken=-flat.perimeter;
    for (size_t i=0;i<points.size();++i) taken+=glm::length(points[(i+1)%points.size()]-points[i]);
    const float depth=std::min(std::sqrt(std::max(0.f,spare(at.slack)-static_cast<float>(taken))*span*3.f/(8.f*kSpans)),.04f); // clear of a raised wheel
    for (auto& p : points) if (p.y>axle && p.x>back && p.x<front) {
        const float t=(p.x-back)/span,within=t-std::floor(t);
        p.y-=depth*4*within*(1-within);
    }
    return closedPath(std::move(points));
}
std::vector<std::vector<glm::mat4>> Rig::transforms(const glm::mat4& hull, const Phases& at) const {
    std::vector<std::vector<glm::mat4>> result(batches.size());
    if (!enabled()) return result;
    const std::array<Path,2> belts{shaped(0,at),shaped(1,at)};
    for (size_t i=0;i<batches.size();++i) {
        result[i].reserve(batches[i].placements.size());
        std::array<size_t,2> wheel{};
        for (const auto& p : batches[i].placements) {
            glm::mat4 local;
            if (batches[i].shoes) {
                const double stretch=belts[p.side].perimeter/paths[p.side].perimeter; // next to nothing
                local=belts[p.side].frame((p.phase+at.belt[p.side])*stretch,p.centre.x);
            } else {
                glm::vec3 centre=p.centre;
                if (i<3) centre.y+=at.lift[p.side][wheel[p.side]++];
                float angle=static_cast<float>(i<3 ? at.road[p.side] : at.end[p.side]);
                local=glm::translate(glm::mat4(1),centre)*
                      glm::rotate(glm::mat4(1),angle,glm::vec3(1,0,0))*
                      glm::rotate(glm::mat4(1),p.side ? 0.0f : static_cast<float>(tau*.5),glm::vec3(0,1,0));
            }
            result[i].push_back(hull*local);
        }
    }
    return result;
}
} // namespace RunningGear
