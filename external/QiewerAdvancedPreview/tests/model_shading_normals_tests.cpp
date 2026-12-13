#include <qiewer_preview/model_shading_normals.h>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

using namespace qiewer::preview::shading;
namespace {
constexpr double pi=3.14159265358979323846;
constexpr size_t budget=64u*1024u*1024u;
void Check(bool ok,const char* message) { if (!ok) { std::cerr<<message<<'\n'; std::exit(1); } }
double Dot(Position a,Position b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
Position Unit(Position a) { const auto len=std::sqrt(Dot(a,a)); return {a[0]/len,a[1]/len,a[2]/len}; }
void Near(Position actual,Position expected) {
    Check(std::abs(Dot(actual,actual)-1.0)<1e-5,"unit finite normal");
    Check(Dot(actual,Unit(expected))>1.0-1e-5,"normal direction");
}
struct Fixture {
    SourceTopology source;
    std::vector<Position> positions;
    void Face(std::initializer_list<uint32_t> ids,uint32_t instance=0) { Face(std::vector<uint32_t>(ids),instance); }
    void Face(const std::vector<uint32_t>& ids,uint32_t instance=0) {
        const auto first=static_cast<uint32_t>(source.corners.size());
        source.faces.push_back({first,static_cast<uint32_t>(ids.size()),instance});
        for (auto id:ids) source.corners.push_back({id,id});
        for (uint32_t j=1;j+1<ids.size();++j) {
            source.triangleCorners.insert(source.triangleCorners.end(),{first,first+j,first+j+1});
        }
    }
    Status Build(Cache& c,size_t bytes=budget,const Cancel& stop={}) const {
        return BuildCache(source,positions.size(),[&](uint32_t i){return positions.at(i);},bytes,c,stop);
    }
    std::vector<CornerNormal> SolveWith(const Cache& c,Mode mode,unsigned angle=30) const {
        std::vector<CornerNormal> r;
        Check(Solve(source,c,mode,angle,[](uint32_t){return Position{0,1,0};},budget,r)==Status::Ok,"solve");
        Check(r.size()==source.corners.size(),"one normal per source corner");
        for (const auto& v:r) Check(std::abs(Dot(v.normal,v.normal)-1.0)<1e-5,"finite output");
        return r;
    }
    std::vector<CornerNormal> Run(Mode mode,unsigned angle=30) const {
        Cache c; Check(Build(c)==Status::Ok,"build cache"); return SolveWith(c,mode,angle);
    }
};
Fixture Hinge(double degrees) {
    Fixture f; const double r=degrees*pi/180;
    f.positions={{0,0,0},{1,0,0},{0,1,0},{0,-std::cos(r),std::sin(r)}};
    f.Face({0,1,2}); f.Face({1,0,3}); return f;
}
void TestAngles() {
    for (unsigned angle:{0u,30u,180u}) {
        auto r=Hinge(0).Run(Mode::Angle,angle);
        Check(r[0].fan==r[4].fan && r[1].fan==r[3].fan,"N01 coplanar");
        for (const auto& v:r) Near(v.normal,{0,0,1});
    }
    for (double d:{20.,29.99,30.,30.01,40.}) {
        auto r=Hinge(d).Run(Mode::Angle);
        Check((r[0].fan==r[4].fan)==(d<=30.),"N02 threshold");
        auto smooth=Hinge(d).Run(Mode::Smooth), all=Hinge(d).Run(Mode::Angle,180);
        for (size_t i=0;i<all.size();++i) Near(all[i].normal,smooth[i].normal);
    }
    std::cout<<"N01 N02 PASS\n";
}
void TestCube() {
    Fixture f; f.positions={{-1,-1,-1},{1,-1,-1},{1,1,-1},{-1,1,-1},{-1,-1,1},{1,-1,1},{1,1,1},{-1,1,1}};
    f.Face({3,2,1,0}); f.Face({4,5,6,7}); f.Face({0,1,5,4}); f.Face({1,2,6,5}); f.Face({2,3,7,6}); f.Face({3,0,4,7});
    const auto flat=f.Run(Mode::Flat), angle=f.Run(Mode::Angle), smooth=f.Run(Mode::Smooth);
    for (size_t i=0;i<flat.size();++i) {
        Near(flat[i].normal,flat[(i/4)*4].normal);
        Near(angle[i].normal,flat[i].normal);
        Near(smooth[i].normal,f.positions[f.source.corners[i].renderIndex]);
        for (size_t j=0;j<i;++j) if(f.source.corners[j].renderIndex==f.source.corners[i].renderIndex) {
            Check(angle[i].fan!=angle[j].fan && smooth[i].fan==smooth[j].fan,"N03 cube fans");
        }
    }
    std::cout<<"N03 PASS\n";
}
void TestCylinder() {
    Fixture f; constexpr uint32_t n=24;
    for (int h=0;h<2;++h) for (uint32_t i=0;i<n;++i) {
        const double a=2*pi*i/n; f.positions.push_back({std::cos(a),std::sin(a),static_cast<double>(h)});
    }
    std::vector<uint32_t> bottom,top;
    for(uint32_t i=0;i<n;++i) { const uint32_t j=(i+1)%n; f.Face({i,j,j+n,i+n}); bottom.push_back(n-1-i);top.push_back(i+n); }
    f.Face(bottom);f.Face(top);
    const auto r=f.Run(Mode::Angle);
    for(size_t i=0;i<4*n;++i) { auto p=f.positions[f.source.corners[i].renderIndex]; Near(r[i].normal,{p[0],p[1],0}); }
    for(size_t i=4*n;i<5*n;++i) Near(r[i].normal,{0,0,-1});
    for(size_t i=5*n;i<6*n;++i) Near(r[i].normal,{0,0,1});
    std::cout<<"N04 PASS\n";
}
void TestPolygons() {
    Fixture f;f.positions={{0,0,0},{2,0,0},{2,2,1},{0,2,0}};f.Face({0,1,2,3});
    auto a=f.Run(Mode::Flat);f.source.triangleCorners={0,1,3,1,2,3};auto b=f.Run(Mode::Flat);
    for(size_t i=0;i<a.size();++i) {Near(a[i].normal,{-2,-2,8});Near(b[i].normal,a[i].normal);Check(a[i].fan==a[0].fan,"flat polygon fan");}
    Cache c;Check(f.Build(c)==Status::Ok && c.links.empty(),"no triangulation edges");
    Fixture concave;concave.positions={{0,0,0},{2,0,0},{2,2,0},{1,1,0},{0,2,0}};concave.Face({0,1,2,3,4});
    concave.source.triangleCorners={0,1,3,1,2,3,0,3,4};
    for(const auto& v:concave.Run(Mode::Flat)) Near(v.normal,{0,0,1});
    const std::vector<uint32_t> boundary={0,1,1,2,2,3,3,4,4,0};
    std::vector<uint32_t> tris;for(auto sc:concave.source.triangleCorners) tris.push_back(concave.source.corners[sc].renderIndex);
    Remap wire;
    Check(BuildRemap(concave.source,concave.Run(Mode::Flat),concave.positions.size(),tris,boundary,
        [&](uint32_t i){return concave.positions[i];},[](uint32_t,unsigned){return TexCoord{};},[](size_t){return 0u;},100,budget,wire)==Status::Ok,"concave polygon remap");
    Check(wire.wireIndices.size()==boundary.size(),"no extra triangulation wire edges");
    for(size_t i=0;i<boundary.size();++i) Check(wire.vertices[wire.wireIndices[i]].originalRenderIndex==boundary[i],"polygon boundary preserved");
    std::cout<<"N05 normal/diagonal independence and polygon wire remap PASS\n";
}
void TestChainAndWeights() {
    Fixture f;const double r=25*pi/180;
    // Rotate the first normal around X, then around Y: each link 25 deg,
    // first/last normals differ by more than 30 deg.
    f.positions={{0,0,0},{0,1,0},{1,0,0},{0,-std::cos(r),std::sin(r)},{-std::cos(r),0,std::sin(r)}};
    // A consistent chain about 0: normals +Z, rotated around X, then around
    // the third radial edge. Construct the third by rotating first radial.
    f.positions[4]={-std::cos(r),-std::sin(r)*std::sin(r),-std::sin(r)*std::cos(r)};
    f.Face({0,2,1});f.Face({2,0,3});f.Face({3,0,4});
    auto chain=f.Run(Mode::Angle);
    Check(chain[0].fan==chain[4].fan && chain[0].fan==chain[7].fan,"N06 transitive fan");
    Cache c;Check(f.Build(c)==Status::Ok,"chain cache");
    Check(Dot(c.faceNormals[0],c.faceNormals[2])<std::cos(30*pi/180),"N06 first/last hard angle");
    auto weighted=Hinge(60);weighted.positions[2]={std::sqrt(3.),1,0};
    auto w=weighted.Run(Mode::Smooth);
    Near(w[0].normal,{0,3*std::sin(pi/3),1+3*std::cos(pi/3)});
    Check(w[0].fan==w[4].fan,"N07 weighted common fan");
    std::cout<<"N06 N07 PASS\n";
}
void TestIllegal() {
    auto f=Hinge(30);f.positions.push_back({0,0,-1});f.Face({1,0,4});
    auto r=f.Run(Mode::Smooth);Check(r[0].fan!=r[4].fan && r[0].fan!=r[7].fan && r[4].fan!=r[7].fan,"N08 nonmanifold");
    f=Hinge(30);std::swap(f.source.corners[3],f.source.corners[4]);r=f.Run(Mode::Smooth);Check(r[0].fan!=r[3].fan,"same winding");
    f=Hinge(30);f.source.faces[1].instance=1;r=f.Run(Mode::Smooth);Check(r[0].fan!=r[4].fan,"instance boundary");
    f=Hinge(30);f.positions.push_back({0,-1,1});f.source.corners[3]={4,4};r=f.Run(Mode::Smooth);Check(r[0].fan!=r[4].fan,"point only");
    f=Hinge(30);f.source.corners[5]={2,2};r=f.Run(Mode::Smooth);Check(r[0].fan!=r[4].fan,"duplicate face");Near(r[0].normal,{0,0,1});
    f=Hinge(30);f.positions[3]={0,0,0};r=f.Run(Mode::Smooth);Near(r[4].normal,{0,1,0});
    f.positions[3]={std::numeric_limits<double>::infinity(),0,0};r=f.Run(Mode::Smooth);Near(r[4].normal,{0,1,0});
    f=Hinge(180);f.positions[3]={0,2,0};r=f.Run(Mode::Smooth);Near(r[0].normal,{0,0,1});Near(r[4].normal,{0,0,-1});
    std::cout<<"N08 N09 PASS\n";
}
void TestTopologyReviewRegressions() {
    // Same-side overlapping triangles sharing a full edge, reversed winding.
    Fixture overlap; overlap.source.identity=Identity::ExactPosition;
    overlap.positions={{0,0,0},{2,0,0},{0,2,0},{2,0,0},{0,0,0},{0.25,0.5,0}};
    overlap.Face({0,1,2}); overlap.Face({3,4,5});
    for (const auto identity:{Identity::ExactPosition,Identity::IndexedWithSeams}) {
        overlap.source.identity=identity;
        Cache c; Check(overlap.Build(c)==Status::Ok && c.links.empty(),"overlapping inferred edge rejected");
        const auto r=overlap.SolveWith(c,Mode::Angle,180);
        Check(r[0].fan!=r[4].fan,"overlap fans independent");
        Near(r[0].normal,{0,0,1}); Near(r[4].normal,{0,0,-1});
    }
    // A nearly folded, but not coplanar, edge is not an overlap.
    auto folded=Hinge(179.999); folded.source.identity=Identity::ExactPosition;
    Cache fc; Check(folded.Build(fc)==Status::Ok && fc.links.size()==1,"near 180 fold is not overlap");
    auto shells=Hinge(45);
    const auto copy=shells.positions; shells.positions.insert(shells.positions.end(),copy.begin(),copy.end());
    shells.Face({4,5,6});shells.Face({5,4,7});
    for (const auto identity:{Identity::Indexed,Identity::IndexedWithSeams}) {
        shells.source.identity=identity;
        Cache c; Check(shells.Build(c)==Status::Ok && c.links.size()==2,"explicit coincident shell adjacency retained");
        const auto r=shells.SolveWith(c,Mode::Smooth);
        Check(r[0].fan==r[4].fan && r[6].fan==r[10].fan && r[0].fan!=r[6].fan,"separate shell fans");
        Near(r[0].normal,{0,std::sin(pi/8),std::cos(pi/8)});
        Near(r[6].normal,r[0].normal);
    }
    // Equal low 32 bits but different accessor/domain IDs are independent.
    for(size_t i=6;i<shells.source.corners.size();++i) {
        auto& corner=shells.source.corners[i];
        const uint64_t id=(uint64_t{0xabcdef01u}<<32u)|(corner.renderIndex-4u);
        corner=SourceCorner{id,corner.renderIndex};
        Check(corner.GeometricId()==id,"full 64-bit geometry identity retained");
    }
    shells.source.identity=Identity::Indexed;
    Cache domains;Check(shells.Build(domains)==Status::Ok && domains.links.size()==2,"distinct high-word identities");
    shells.source.identity=Identity::ExactPosition;
    Cache ambiguous; Check(shells.Build(ambiguous)==Status::Ok && ambiguous.links.empty(),"triangle soup ambiguous shells disconnected");
    // True duplicate indexed faces remain ineligible even when a different
    // edge would have had only two incidents.
    auto duplicate=Hinge(45); duplicate.Face({0,1,2});
    Cache dc; Check(duplicate.Build(dc)==Status::Ok && dc.links.empty(),"indexed duplicate incidence blocked");
    std::cout<<"Review topology regressions PASS\n";
}
void TestMidFlightCancellation() {
    Fixture f;
    constexpr uint32_t count=4096;
    for(uint32_t i=0;i<count;++i) {
        const double x=double(count-i)*2;
        const uint32_t b=static_cast<uint32_t>(f.positions.size());
        f.positions.insert(f.positions.end(),{{x,0,0},{x+1,0,0},{x,1,0}});f.Face({b,b+1,b+2});
    }
    Cache old;old.links.push_back({1,2,3,4,0.5});
    size_t polls=0,reads=0;
    // All coordinates are read before the first sorting phase. Interrupt
    // within its comparator rather than at function entry or final publish.
    const auto status=BuildCache(f.source,f.positions.size(),[&](uint32_t i){++reads;return f.positions[i];},budget,old,
        [&]{return reads==f.positions.size() && ++polls>15;});
    Check(status==Status::Cancelled && reads==f.positions.size() && old.links.size()==1 && old.links[0].cosine==0.5,"cancel cache during sort preserves output");
    Cache c;Check(f.Build(c)==Status::Ok,"cache after cancellation");
    Check(f.Build(c,f.source.corners.size()*256u)==Status::Budget,"cache existing capacity charged");
    auto r=f.SolveWith(c,Mode::Smooth);const auto oldFan=r[0].fan;
    polls=0;
    Check(Solve(f.source,c,Mode::Angle,30,[](uint32_t){return Position{0,1,0};},budget,r,[&]{return ++polls>4;})==Status::Cancelled && r[0].fan==oldFan && r.size()==f.source.corners.size(),"mid-solve cancel rollback");
    Check(Solve(f.source,c,Mode::Smooth,30,[](uint32_t){return Position{0,1,0};},f.source.corners.size()*96u,r)==Status::Budget,"solve previous capacity charged");
    std::vector<uint32_t> indices;for (auto sc:f.source.triangleCorners) indices.push_back(f.source.corners[sc].renderIndex);
    Remap remap;remap.indices={99};reads=0;polls=0;
    const auto remapStatus=BuildRemap(f.source,r,f.positions.size(),indices,{},[&](uint32_t i){++reads;return f.positions[i];},
        [](uint32_t,unsigned){return TexCoord{};},[](size_t){return 0u;},f.positions.size(),budget,remap,
        [&]{return reads==indices.size() && ++polls>5;});
    Check(remapStatus==Status::Cancelled && reads==indices.size() && remap.indices==std::vector<uint32_t>{99},"cancel remap during sort preserves output");
    const size_t admission=indices.size()*256u+f.positions.size()*sizeof(uint32_t);
    Remap fresh;
    const auto remapWith=[&](Remap& out) { return BuildRemap(f.source,r,f.positions.size(),indices,{},[&](uint32_t i){return f.positions[i];},
        [](uint32_t,unsigned){return TexCoord{};},[](size_t){return 0u;},f.positions.size(),admission,out); };
    Check(remapWith(fresh)==Status::Ok,"exact fresh remap admission");
    const auto saved=fresh.indices;
    Check(remapWith(fresh)==Status::Budget && fresh.indices==saved,"retained remap capacity charged");
    std::cout<<"Mid-flight cancellation and retained output budget PASS\n";
}
void TestSeamsAndBudget() {
    auto f=Hinge(30);f.positions.push_back(f.positions[0]);f.positions.push_back(f.positions[1]);
    f.source.corners[3]={5,5};f.source.corners[4]={4,4};
    auto indexed=f.Run(Mode::Smooth);Check(indexed[0].fan!=indexed[4].fan,"index separation");
    for(auto identity:{Identity::IndexedWithSeams,Identity::ExactPosition}) {
        f.source.identity=identity; f.positions[4][0]=-0.0;
        auto r=f.Run(Mode::Angle);Check(r[0].fan==r[4].fan,"exact reversed seam");Near(r[0].normal,r[4].normal);
    }
    f.positions.push_back({0,0,2});f.Face({5,4,6});f.source.identity=Identity::IndexedWithSeams;
    auto r=f.Run(Mode::Smooth);Check(r[0].fan!=r[4].fan,"ambiguous seam not guessed");
    Cache c;Check(f.Build(c)==Status::Ok,"cache once");const auto count=c.links.size();
    Check(f.Build(c,1)==Status::Budget && c.links.size()==count,"budget atomic cache");
    Check(f.Build(c,budget,[]{return true;})==Status::Cancelled && c.links.size()==count,"cancel atomic cache");
    for(unsigned angle=0;angle<=180;++angle) f.SolveWith(c,Mode::Angle,angle);
    std::vector<CornerNormal> out={{{1,0,0},42}};
    const auto imported=[](uint32_t){return Position{0,1,0};};
    Check(Solve(f.source,c,Mode::Angle,30,imported,1,out)==Status::Budget && out[0].fan==42,"budget atomic solve");
    Check(Solve(f.source,c,Mode::Angle,181,imported,budget,out)==Status::Invalid && out[0].fan==42,"invalid angle");
    Check(Solve(f.source,c,Mode::Angle,30,imported,budget,out,[]{return true;})==Status::Cancelled && out[0].fan==42,"cancel atomic solve");
    std::cout<<"N10/N11 topology subset, N14 CPU budget/reuse subset PASS\n";
}
void TestRemap() {
    auto f=Hinge(60);
    std::vector<uint32_t> original;
    for (auto c:f.source.triangleCorners) original.push_back(f.source.corners[c].renderIndex);
    const std::vector<uint32_t> wire={0,1,1,2,2,0,1,3,3,0};
    const std::vector<TexCoord> uv0={{0,0},{1,0},{0,1},{0,1}};
    const std::vector<TexCoord> uv1={{0,0},{1,0},{0,1},{0,-1}};
    const auto pos=[&](uint32_t i){return f.positions[i];};
    const auto uv=[&](uint32_t i,unsigned set){return set==0 ? uv0[i] : uv1[i];};
    auto validate=[&](const Remap& remap) {
        Check(remap.indices.size()==original.size(),"triangle count/order");
        Check(remap.wireIndices.size()==wire.size(),"wire count");
        for(size_t i=0;i<original.size();++i) {
            const auto ix=remap.indices[i]; Check(ix<remap.vertices.size(),"valid remapped triangle index");
            Check(remap.vertices[ix].originalRenderIndex==original[i],"original render attributes preserved by mapping");
        }
        for(size_t i=0;i<wire.size();++i) {
            const auto ix=remap.wireIndices[i];Check(ix<remap.vertices.size(),"valid wire index");
            Check(remap.vertices[ix].originalRenderIndex==wire[i],"wire preserves source endpoints");
        }
        for(const auto& v:remap.vertices) {
            const Position t={v.tangent[0],v.tangent[1],v.tangent[2]};
            Check(std::abs(Dot(t,t)-1)<1e-5 && std::abs(Dot(t,v.normal))<1e-5,"orthonormal tangent");
            Check(std::abs(v.tangent[3])==1,"handedness sign");
        }
    };
    Cache cache;Check(f.Build(cache)==Status::Ok,"remap cache");
    const auto shared=f.SolveWith(cache,Mode::Smooth);
    Remap r;
    auto build=[&](const std::vector<CornerNormal>& normals,const ReadNormalUVSet& set,size_t maxVertices=100u,size_t bytes=budget) {
        return BuildRemap(f.source,normals,f.positions.size(),original,wire,pos,uv,set,maxVertices,bytes,r);
    };
    Check(build(shared,[](size_t){return 0u;})==Status::Ok,"mirrored uv remap");validate(r);
    Check(r.indices[0]!=r.indices[4] && r.indices[1]!=r.indices[3],"mirrored tangent split");
    Check(r.vertices[r.indices[0]].tangent[3]==-r.vertices[r.indices[4]].tangent[3],"opposite handedness");
    Near(r.vertices[r.indices[0]].normal,r.vertices[r.indices[4]].normal);
    Check(build(shared,[](size_t tri){return static_cast<unsigned>(tri);})==Status::Ok,"UV0/UV1 remap");validate(r);
    Check(r.indices[0]!=r.indices[4],"material UV set split");
    const auto hard=f.SolveWith(cache,Mode::Angle,30);
    Check(build(hard,[](size_t){return 1u;})==Status::Ok,"hard edge remap");validate(r);
    Check(r.indices[0]!=r.indices[4],"hard fan split");
    const auto old=r.indices;
    Check(build(hard,[](size_t){return 1u;},1u)==Status::Budget && r.indices==old,"remap vertex budget rollback");
    Check(build(hard,[](size_t){return 1u;},100u,1u)==Status::Budget && r.indices==old,"remap byte budget rollback");
    const auto degenerate=[](uint32_t,unsigned){return TexCoord{};};
    Check(BuildRemap(f.source,shared,f.positions.size(),original,wire,pos,degenerate,[](size_t){return 0u;},100,budget,r)==Status::Ok,"degenerate UV fallback");validate(r);

    // Split original render indices in the same smooth fan (identical pos, uv0, uv1)
    // must merge, average tangents, and map wireIndices; differing uv1 must remain split.
    Fixture split;
    split.positions={{0,0,0},{1,0,0},{0,1,0},{1,0,0},{0,0,0},{0,-0.8660254,0.5}};
    split.source.faces.push_back({0,3,0});
    split.source.faces.push_back({3,3,0});
    for (uint32_t i=0;i<6;++i) split.source.corners.push_back({i<3?i:(i==3?1u:(i==4?0u:3u)),i});
    split.source.triangleCorners={0,1,2,3,4,5};
    split.source.identity=Identity::ExactPosition;
    Cache splitCache; Check(split.Build(splitCache)==Status::Ok,"split remap cache");
    const auto splitSolved=split.SolveWith(splitCache,Mode::Angle,45);
    Check(splitSolved[0].fan==splitSolved[4].fan && splitSolved[1].fan==splitSolved[3].fan,"split smooth fan");
    const std::vector<uint32_t> splitOrig={0,1,2,3,4,5};
    const std::vector<uint32_t> splitWire={0,1,1,2,2,0,3,4,4,5,5,3};
    const std::vector<TexCoord> splitUv0={{0,0},{1,0},{0,1},{1,0},{0,0},{0,-1}};
    std::vector<TexCoord> splitUv1={{0,0},{1,0},{0,1},{1,0},{0,0},{0,-1}};
    Remap merged;
    Check(BuildRemap(split.source,splitSolved,split.positions.size(),splitOrig,splitWire,
        [&](uint32_t i){return split.positions[i];},
        [&](uint32_t i,unsigned set){return set==0?splitUv0[i]:splitUv1[i];},
        [](size_t){return 0u;},100,budget,merged)==Status::Ok,"split original render indices merge");
    Check(merged.indices[0]==merged.indices[4] && merged.indices[1]==merged.indices[3],"merged across split original vertices");
    Check(merged.vertices.size()==4u,"merged vertex count");
    for(size_t i=0;i<splitWire.size();++i) {
        const auto ix=merged.wireIndices[i];
        Check(ix<merged.vertices.size(),"valid merged wire index");
    }
    Check(merged.wireIndices[0]==merged.wireIndices[7] && merged.wireIndices[1]==merged.wireIndices[6],"wireIndices resolve across merged render indices");
    splitUv1[3]={0.5,0.5};
    Check(BuildRemap(split.source,splitSolved,split.positions.size(),splitOrig,splitWire,
        [&](uint32_t i){return split.positions[i];},
        [&](uint32_t i,unsigned set){return set==0?splitUv0[i]:splitUv1[i];},
        [](size_t){return 0u;},100,budget,merged)==Status::Ok,"uv1 seam preserved");
    Check(merged.indices[1]!=merged.indices[3] && merged.indices[0]==merged.indices[4],"uv1 seam split while matching corner merges");
    std::cout<<"N10/N13 CPU remap, UV set, mirrored tangent, smooth-fan merge and wire subset PASS\n";
}
} // namespace
int main() { TestAngles();TestCube();TestCylinder();TestPolygons();TestChainAndWeights();TestIllegal();TestTopologyReviewRegressions();TestMidFlightCancellation();TestSeamsAndBudget();TestRemap();return 0; }
