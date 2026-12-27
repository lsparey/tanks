#include "render/Mesh.h"
#include "scene/TreeGenerator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <future>
#include <map>
#include <set>
#include <stdexcept>

namespace {
void require(bool b, const char* message) { if (!b) throw std::runtime_error(message); }
using Geometry = std::array<Mesh::Geometry, 9>;
Geometry build(const TreeGenerator::Tree& tree) {
    Geometry result;
    for (int lod = 0; lod < 3; ++lod) {
        result[lod*2] = Mesh::treeBarkGeometry(glm::vec3(1), tree, lod);
        result[lod*2+1] = Mesh::treeLeafGeometry(glm::vec3(1), tree, lod);
    }
    result[6] = Mesh::treeLeafGeometry(glm::vec3(1), tree, 3);
    result[7] = Mesh::treeDistantBarkGeometry(glm::vec3(1),tree);
    result[8] = Mesh::treeDistantLeafGeometry(glm::vec3(1),tree);
    return result;
}
bool inside(glm::vec3 p, const Mesh::Geometry& mesh) {
    const glm::vec3 ray = glm::normalize(glm::vec3(.173f,.317f,1));
    int hits = 0;
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        glm::vec3 a = mesh.vertices[mesh.indices[i]].position;
        glm::vec3 e1 = mesh.vertices[mesh.indices[i+1]].position - a;
        glm::vec3 e2 = mesh.vertices[mesh.indices[i+2]].position - a;
        glm::vec3 h = glm::cross(ray,e2);
        float d = glm::dot(e1,h);
        if (std::abs(d) < 1e-10f) continue;
        glm::vec3 s = p-a;
        float u = glm::dot(s,h)/d;
        glm::vec3 q = glm::cross(s,e1);
        float v = glm::dot(ray,q)/d;
        float t = glm::dot(e2,q)/d;
        if (u>=0 && v>=0 && u+v<=1 && t>1e-7f) hits += d<0 ? 1 : -1;
    }
    return hits != 0;
}
// Vertices the GPU must process per triangle, with a 16-entry FIFO cache.
double missesPerTriangle(const Mesh::Geometry& mesh) {
    std::deque<uint32_t> cache;
    size_t misses = 0;
    for (uint32_t index : mesh.indices) {
        if (std::find(cache.begin(),cache.end(),index) != cache.end()) continue;
        ++misses;
        cache.push_back(index);
        if (cache.size() > 16) cache.pop_front();
    }
    return double(misses) / double(mesh.indices.size()/3);
}
}
int main() {
    std::array<TreeGenerator::Tree,3> trees;
    std::array<std::future<Geometry>,3> jobs;
    for (int i=0;i<3;++i) {
        trees[i] = TreeGenerator::generate(i+1,static_cast<TreeGenerator::Species>(i),1);
        // Exercise all mesh paths with a bounded sample of actual leaf
        // orientations; the full skeleton and its fine twigs remain present.
        trees[i].sprays.resize(64);
        jobs[i] = std::async(std::launch::async,[&,i]{ return build(trees[i]); });
    }
    for (int i=0;i<3;++i) {
        auto serial = build(trees[i]);
        auto parallel = jobs[i].get();
        // Scattered triangles need almost two each, which once cost 3.5 ms a frame.
        for (int leaves : {1,3,5,8})
            require(missesPerTriangle(serial[leaves]) < 1.45, "Leaf triangles are in a poor order for the GPU");
        for (int mesh=0;mesh<9;++mesh) {
            const auto& a=serial[mesh]; const auto& b=parallel[mesh];
            require(a.indices==b.indices && a.vertices.size()==b.vertices.size(), "Parallel build changed topology");
            for (size_t j=0;j<a.vertices.size();++j) {
                const auto& v=a.vertices[j]; const auto& w=b.vertices[j];
                require(v.position==w.position && v.normal==w.normal && v.color==w.color && v.uv==w.uv, "Parallel build changed a vertex");
                require(std::isfinite(glm::dot(v.position,v.position)) && std::abs(glm::length(v.normal)-1)<1e-4f, "Invalid mesh vertex");
            }
            for (auto index:a.indices) require(index<a.vertices.size(), "Invalid index");
        }
    }
    for (int species=0;species<3;++species) {
        auto tree=TreeGenerator::generate(7,static_cast<TreeGenerator::Species>(species),1);
        // Sample every bough, including the crown leader, without a full-size
        // asset build in the test suite.
        std::map<uint32_t,TreeGenerator::Tree> boughs;
        for (const auto& spray:tree.sprays) {
            auto& bough=boughs[spray.group];
            bough.species=tree.species;
            if (bough.sprays.size()<2) bough.sprays.push_back(spray);
        }
        tree.sprays.clear();
        for (const auto& [id,bough]:boughs)
            tree.sprays.insert(tree.sprays.end(),bough.sprays.begin(),bough.sprays.end());
        auto job=std::async(std::launch::async,[&]{return Mesh::treeFoliageGeometry(glm::vec3(1),tree);});
        auto grouped=Mesh::treeFoliageGeometry(glm::vec3(1),tree);
        auto parallel=job.get();
        require(grouped.groups.size()==boughs.size(), "Lost a bough");
        require(grouped.mesh.indices==parallel.mesh.indices, "Non-deterministic grouped topology");
        require(grouped.mesh.vertices.size()==parallel.mesh.vertices.size(), "Non-deterministic grouped vertices");
        for (size_t i=0;i<grouped.mesh.vertices.size();++i) {
            const auto& a=grouped.mesh.vertices[i]; const auto& b=parallel.mesh.vertices[i];
            require(a.position==b.position && a.normal==b.normal && a.uv==b.uv && a.color==b.color,
                    "Parallel grouped build changed a vertex");
        }
        uint32_t nextIndex=0;
        for (size_t i=0;i<grouped.groups.size();++i) {
            const auto& group=grouped.groups[i];
            const auto& other=parallel.groups[i];
            require(group.center==other.center && group.radius==other.radius && group.seed==other.seed &&
                    group.cullRadius==other.cullRadius && group.cullRadius>=group.radius,
                    "Non-deterministic bough metadata");
            for (int lod=0;lod<5;++lod) {
                const auto& range=lod == 1 ? group.shadowMedium : lod == 2 ? group.shadowFar
                    : group.levels[lod >= 3 ? lod-2 : lod];
                auto standalone=lod >= 3 ? Mesh::treeDistantLeafGeometry(glm::vec3(1),boughs.at(group.seed),lod == 3 ? .18f : .5f)
                    : Mesh::treeLeafGeometry(glm::vec3(1),boughs.at(group.seed),lod);
                require(range.firstIndex==nextIndex && range.indexCount==standalone.indices.size(),
                        "Overlapping or incomplete bough range");
                require(range.vertexOffset==0 && range.instanceCount==0 && range.firstInstance==0,
                        "Asset contains runtime draw state");
                for (uint32_t j=0;j<range.indexCount;++j) {
                    auto index=grouped.mesh.indices.at(range.firstIndex+j);
                    const auto& vertex=grouped.mesh.vertices.at(index);
                    require(vertex.position==standalone.vertices[standalone.indices[j]].position,
                            "Grouping moved foliage or included another bough");
                    require(glm::length(vertex.position-group.center) <= (lod >= 3 ? group.cullRadius : group.radius)+1e-5f,
                            "Foliage outside bough culling bound");
                }
                nextIndex+=range.indexCount;
                if (lod != 2) continue;
                const auto& near=group.levels[0];
                // Then close leaves: rounder ones from the near level's own vertices.
                auto closeMesh=Mesh::treeLeafGeometry(glm::vec3(1),boughs.at(group.seed),Mesh::kCloseLeaves);
                require(group.close.firstIndex==nextIndex && group.close.indexCount==closeMesh.indices.size() &&
                        group.close.indexCount>near.indexCount, "Incomplete close leaves");
                for (uint32_t j=0;j<group.close.indexCount;++j) {
                    const auto& vertex=grouped.mesh.vertices.at(grouped.mesh.indices.at(group.close.firstIndex+j));
                    require(vertex.position==closeMesh.vertices[closeMesh.indices[j]].position,
                            "Close leaves differ from the near level's vertices");
                    require(glm::length(vertex.position-group.center) <= group.radius+1e-5f, "Close leaf outside bough");
                }
                nextIndex+=group.close.indexCount;
                // Then the near leaves' shadow: the same surface, each side once.
                const auto& shadow=group.shadowNear;
                require(shadow.firstIndex==nextIndex && shadow.indexCount<near.indexCount*7/10,
                        "Near shadow draws leaves twice");
                std::set<std::array<uint32_t,3>> surface, cast;
                auto collect=[&](const auto& part, auto& triangles) {
                    for (uint32_t j=0;j<part.indexCount;j+=3) {
                        std::array<uint32_t,3> t;
                        for (uint32_t k=0;k<3;++k) t[k]=grouped.mesh.indices.at(part.firstIndex+j+k);
                        std::sort(t.begin(),t.end());
                        triangles.insert(t);
                    }
                };
                collect(near,surface); collect(shadow,cast);
                require(surface==cast && cast.size()*3==shadow.indexCount, "Near shadow differs from the leaves");
                nextIndex+=shadow.indexCount;
            }
        }
        require(nextIndex==grouped.mesh.indices.size(), "Unowned foliage geometry");
    }
    // Production-density far meshes must provide a large actual reduction,
    // including oak, whose previous lowest level still kept every leaf.
    for (int variant=0; variant<6; ++variant) {
        auto tree=TreeGenerator::generate(variant+1,static_cast<TreeGenerator::Species>(variant/2),
                                          variant%2 == 0 ? .88f : 1.f);
        std::map<uint32_t,TreeGenerator::Tree> boughs;
        for (const auto& spray : tree.sprays) {
            auto& bough=boughs[spray.group];
            bough.species=tree.species;
            bough.sprays.push_back(spray);
        }
        size_t previous=0, reduced=0;
        for (const auto& [id,bough] : boughs) {
            previous += Mesh::treeLeafGeometry(glm::vec3(1),bough,2).indices.size();
            auto mesh=Mesh::treeDistantLeafGeometry(glm::vec3(1),bough);
            require(!mesh.indices.empty(),"Far LOD dropped an occupied bough");
            reduced += mesh.indices.size();
        }
        require(reduced*5 < previous,"Far foliage failed to remove at least 80% of triangles");
        auto bark=Mesh::treeDistantBarkGeometry(glm::vec3(1),tree);
        auto oldBark=Mesh::treeBarkGeometry(glm::vec3(1),tree,2);
        require(!bark.indices.empty() && bark.indices.size()*2 < oldBark.indices.size(),
                "Far bark did not substantially reduce geometry");
    }
    for (const auto& leaf:trees[2].sprays) {
        TreeGenerator::Tree one; one.species=TreeGenerator::Species::Oak; one.sprays={leaf};
        auto near=Mesh::treeLeafGeometry(glm::vec3(1),one,0);
        auto proxy=Mesh::treeLeafGeometry(glm::vec3(1),one,3);
        for (int lod=0;lod<3;++lod) {
            auto mesh=Mesh::treeLeafGeometry(glm::vec3(1),one,lod);
            // A single leaf is a sheet wound both ways, so it has no inside.
            std::set<std::array<uint32_t,3>> windings;
            for (size_t j=0;j<mesh.indices.size();j+=3)
                for (size_t k=0;k<3;++k)
                    windings.insert({mesh.indices[j+k],mesh.indices[j+(k+1)%3],mesh.indices[j+(k+2)%3]});
            for (size_t j=0;j<mesh.indices.size();j+=3) {
                if (windings.contains({mesh.indices[j],mesh.indices[j+2],mesh.indices[j+1]})) continue;
                const auto& a=mesh.vertices[mesh.indices[j]];
                const auto& b=mesh.vertices[mesh.indices[j+1]];
                const auto& c=mesh.vertices[mesh.indices[j+2]];
                auto face=glm::cross(b.position-a.position,c.position-a.position);
                require(glm::dot(face,a.normal+b.normal+c.normal)>0,"Inverted leaf face");
            }
        }
        for (const auto& vertex:proxy.vertices) require(inside(vertex.position,near),"Oak proxy outside leaf");
        for (size_t j=0;j<proxy.indices.size();j+=3) {
            glm::vec3 center(0);
            for(int k=0;k<3;++k) center+=proxy.vertices[proxy.indices[j+k]].position/3.f;
            require(inside(center,near),"Oak proxy face outside leaf");
        }
    }
}
