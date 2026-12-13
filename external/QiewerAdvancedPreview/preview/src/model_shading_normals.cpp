#include <qiewer_preview/model_shading_normals.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <numeric>
#include <tuple>
#include <utility>

namespace qiewer::preview::shading {
namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr uint32_t kMissing = std::numeric_limits<uint32_t>::max();
Position Add(Position a, Position b) { return {a[0]+b[0], a[1]+b[1], a[2]+b[2]}; }
Position Sub(Position a, Position b) { return {a[0]-b[0], a[1]-b[1], a[2]-b[2]}; }
Position Scale(Position a, double w) { return {a[0]*w, a[1]*w, a[2]*w}; }
double Dot(Position a, Position b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
Position Cross(Position a, Position b) {
    return {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
}
bool Finite(Position p) { return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]); }
Position Unit(Position p) {
    const double scale = std::max({std::abs(p[0]), std::abs(p[1]), std::abs(p[2])});
    if (!Finite(p) || scale == 0.0) return {};
    p = {p[0]/scale, p[1]/scale, p[2]/scale};
    return Scale(p, 1.0/std::sqrt(Dot(p,p)));
}
bool IsZero(Position p) { return p == Position{}; }
bool Stop(const Cancel& cancelled, size_t i) { return (i % 1024u == 0u) && cancelled && cancelled(); }
// std::sort has no cancellation API. A private sentinel unwinds only local
// scratch storage; publication is still exclusively at the successful end.
struct CancelledSort {};
struct SortCheckpoint {
    const Cancel& cancelled;
    size_t comparisons = 0;
    void Check() { if (cancelled && Stop(cancelled, comparisons++)) throw CancelledSort{}; }
};
template<class T> bool Charge(size_t& remaining, const std::vector<T>& v) {
    if (v.capacity() > remaining / sizeof(T)) return false;
    remaining -= v.capacity() * sizeof(T);
    return true;
}
struct Edge { uint32_t a, b, face; };
struct DisjointSet {
    std::vector<uint32_t> parent;
    std::vector<uint8_t> rank;
    explicit DisjointSet(size_t n) : parent(n), rank(n) { std::iota(parent.begin(), parent.end(), 0u); }
    uint32_t Root(uint32_t x) {
        while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; }
        return x;
    }
    void Join(uint32_t a, uint32_t b) {
        a = Root(a); b = Root(b);
        if (a == b) return;
        if (rank[a] < rank[b]) std::swap(a,b);
        parent[b] = a;
        if (rank[a] == rank[b]) ++rank[a];
    }
};
} // namespace

Status BuildCache(const SourceTopology& s, size_t vertexCount, const ReadVertex& position,
                  size_t byteBudget, Cache& output, const Cancel& cancelled) {
    const size_t n = s.corners.size(), nf = s.faces.size();
    if (!position || !n || !nf || n >= kMissing || nf > n/3 ||
        s.identity > Identity::ExactPosition || s.triangleCorners.empty() ||
        s.triangleCorners.size() % 3 != 0) return Status::Invalid;
    // Includes positions, sort keys, edges, signature scratch, face/corner
    // cache and worst-case link storage (one link per pair of edges).
    if (!Charge(byteBudget, output.faceNormals) || !Charge(byteBudget, output.cornerFaces) ||
        !Charge(byteBudget, output.weights) || !Charge(byteBudget, output.links) ||
        n > byteBudget/256u) return Status::Budget;
    if (cancelled && cancelled()) return Status::Cancelled;
    try {
        Cache c;
        c.faceNormals.resize(nf);
        c.cornerFaces.resize(n);
        c.weights.resize(n);
        std::vector<Position> positions(n);
        std::vector<uint8_t> valid(nf, 1u), indexedDuplicate(nf, 0u), positionDuplicate(nf, 0u);
        SortCheckpoint checkpoint{cancelled};
        std::vector<uint32_t> pointIds(n, kMissing), order;
        order.reserve(n);
        size_t begin = 0;
        for (size_t fi = 0; fi < nf; ++fi) {
            const auto& f = s.faces[fi];
            if (f.begin != begin || f.count < 3 || f.count > n-begin) return Status::Invalid;
            for (size_t i = begin; i < begin+f.count; ++i) {
                if (Stop(cancelled,i)) return Status::Cancelled;
                if (s.corners[i].renderIndex >= vertexCount) return Status::Invalid;
                c.cornerFaces[i] = static_cast<uint32_t>(fi);
                positions[i] = position(s.corners[i].renderIndex);
                if (Finite(positions[i])) order.push_back(static_cast<uint32_t>(i));
                else valid[fi] = 0u;
            }
            begin += f.count;
        }
        if (begin != n) return Status::Invalid;
        for (size_t i=0; i<s.triangleCorners.size(); i+=3) {
            if (Stop(cancelled,i)) return Status::Cancelled;
            const auto a=s.triangleCorners[i], b=s.triangleCorners[i+1], d=s.triangleCorners[i+2];
            if (a>=n || b>=n || d>=n || c.cornerFaces[a]!=c.cornerFaces[b] || c.cornerFaces[a]!=c.cornerFaces[d]) return Status::Invalid;
        }
        const auto instance = [&](uint32_t i) { return s.faces[c.cornerFaces[i]].instance; };
        const auto pointKey = [&](uint32_t i) { return std::make_pair(instance(i), positions[i]); };
        std::sort(order.begin(), order.end(), [&](uint32_t a,uint32_t b){ checkpoint.Check(); return pointKey(a)<pointKey(b); });
        uint32_t id=0;
        for (size_t i=0; i<order.size(); ++i) {
            if (Stop(cancelled,i)) return Status::Cancelled;
            if (i && pointKey(order[i-1]) != pointKey(order[i])) ++id;
            pointIds[order[i]]=id;
        }
        // Repeated coordinates make a polygon invalid, but positional face
        // duplication must not erase authoritative index adjacency in distinct
        // coincident shells. Keep the two duplicate decisions separate.
        std::vector<uint64_t> signatures(n);
        std::vector<uint32_t> faceOrder;
        faceOrder.reserve(nf);
        const auto markDuplicates=[&](bool byPosition, std::vector<uint8_t>& duplicate) {
            faceOrder.clear();
            for (size_t fi=0; fi<nf; ++fi) {
                if (Stop(cancelled,fi)) throw CancelledSort{};
                const auto& f=s.faces[fi];
                if (!valid[fi]) continue;
                for (size_t i=f.begin;i<static_cast<size_t>(f.begin)+f.count;++i) {
                    if (Stop(cancelled,i)) throw CancelledSort{};
                    signatures[i]=byPosition ? pointIds[i] : s.corners[i].GeometricId();
                }
                auto first=signatures.begin()+f.begin, end=first+f.count;
                std::sort(first,end,[&](uint64_t a,uint64_t b){checkpoint.Check();return a<b;});
                for (auto i=first+1;i!=end;++i) {
                    checkpoint.Check();
                    if (*i==*(i-1)) { valid[fi]=0; break; }
                }
                if (valid[fi]) faceOrder.push_back(static_cast<uint32_t>(fi));
            }
            // Indexed-only models need the repeated-coordinate validity
            // check above, but never consume positional duplicate face flags.
            if (byPosition && s.identity==Identity::Indexed) return;
            const auto faceLess=[&](uint32_t a,uint32_t b) {
                checkpoint.Check();
                const auto& x=s.faces[a]; const auto& y=s.faces[b];
                if (x.instance!=y.instance) return x.instance<y.instance;
                if (x.count!=y.count) return x.count<y.count;
                return std::lexicographical_compare(signatures.begin()+x.begin,signatures.begin()+x.begin+x.count,
                    signatures.begin()+y.begin,signatures.begin()+y.begin+y.count,
                    [&](uint64_t l,uint64_t r){checkpoint.Check();return l<r;});
            };
            std::sort(faceOrder.begin(),faceOrder.end(),faceLess);
            for (size_t i=1;i<faceOrder.size();++i) {
                if (Stop(cancelled,i)) throw CancelledSort{};
                if (!faceLess(faceOrder[i-1],faceOrder[i])) duplicate[faceOrder[i-1]]=duplicate[faceOrder[i]]=1;
            }
        };
        markDuplicates(true,positionDuplicate);
        if (s.identity!=Identity::ExactPosition) markDuplicates(false,indexedDuplicate);
        std::vector<Edge> edges;
        edges.reserve(n);
        for (size_t fi=0; fi<nf; ++fi) {
            const auto& f=s.faces[fi];
            const auto next=[&](uint32_t j){ return f.begin+(j+1u)%f.count; };
            const Position origin=positions[f.begin];
            Position normal{};
            for (uint32_t j=0; j<f.count; ++j) {
                const uint32_t a=f.begin+j,b=next(j);
                if (Stop(cancelled,a)) return Status::Cancelled;
                // Shift the Newell/area-vector sum to a local origin to avoid
                // cancellation at large world coordinates. Tri/quad give the
                // same cross-product/diagonal-cross direction respectively.
                if (valid[fi]) normal=Add(normal,Cross(Sub(positions[a],origin),Sub(positions[b],origin)));
                // Keep invalid faces in edge incidence counts; never smooth
                // around a third (even degenerate) incident face.
                if (pointIds[a]!=kMissing && pointIds[b]!=kMissing && pointIds[a]!=pointIds[b]) {
                    edges.push_back({a,b,static_cast<uint32_t>(fi)});
                }
            }
            normal=Unit(normal);
            if (IsZero(normal)) valid[fi]=0;
            if (!valid[fi]) continue;
            c.faceNormals[fi]=normal;
            for (uint32_t j=0; j<f.count; ++j) {
                const uint32_t a=f.begin+j;
                if (Stop(cancelled,a)) return Status::Cancelled;
                const auto u=Unit(Sub(positions[f.begin+(j==0u ? f.count-1u : j-1u)],positions[a]));
                const auto v=Unit(Sub(positions[next(j)],positions[a]));
                if (!IsZero(u) && !IsZero(v)) c.weights[a]=std::acos(std::clamp(Dot(u,v),-1.0,1.0));
            }
        }
        // Explicit index pairs have priority. Only unmatched singleton index
        // edges may participate in a seam match, and only when the entire
        // position-edge group has exactly two opposite incident edges.
        std::vector<uint8_t> seam(n,0);
        const auto connect=[&](const Edge& a,const Edge& b,bool byPosition) {
            const auto& duplicate=byPosition ? positionDuplicate : indexedDuplicate;
            if (a.face==b.face || !valid[a.face] || !valid[b.face] || duplicate[a.face] || duplicate[b.face]) return;
            if (pointIds[a.a]!=pointIds[b.b] || pointIds[a.b]!=pointIds[b.a]) return;
            const auto& na=c.faceNormals[a.face]; const auto& nb=c.faceNormals[b.face];
            // Two triangles with a full reversed common edge, opposite normals
            // and the same plane overlap on the same side of that edge. Do not
            // infer a fan through this conflict. A genuinely folded near-180
            // degree edge remains eligible (independent of the Angle tolerance).
            const auto cross=Cross(na,nb);
            if (s.faces[a.face].count==3 && s.faces[b.face].count==3 &&
                Dot(na,nb)<0 && Dot(cross,cross)<=1e-24) return;
            c.links.push_back({a.a,b.b,a.b,b.a,std::clamp(Dot(na,nb),-1.0,1.0)});
        };
        c.links.reserve(edges.size()/2);
        const auto group=[&](bool byPosition) -> Status {
            const auto idOf=[&](uint32_t i)->uint64_t { return byPosition ? pointIds[i] : s.corners[i].GeometricId(); };
            const auto key=[&](const Edge& e) {
                const auto a=idOf(e.a),b=idOf(e.b);
                return std::make_tuple(instance(e.a),std::min(a,b),std::max(a,b));
            };
            std::sort(edges.begin(),edges.end(),[&](const Edge& a,const Edge& b){checkpoint.Check();return key(a)<key(b);});
            for (size_t i=0; i<edges.size();) {
                checkpoint.Check();
                size_t end=i+1;
                while (end<edges.size() && key(edges[i])==key(edges[end])) {
                    if (Stop(cancelled,end)) return Status::Cancelled;
                    ++end;
                }
                const auto& a=edges[i];
                if (idOf(a.a)!=idOf(a.b)) {
                    if (end-i==2) {
                        const auto& b=edges[i+1];
                        const bool eligible=!byPosition || s.identity==Identity::ExactPosition || (seam[a.a] && seam[b.a]);
                        if (eligible && idOf(a.a)==idOf(b.b) && idOf(a.b)==idOf(b.a)) connect(a,b,byPosition);
                    } else if (!byPosition && end-i==1) seam[a.a]=1;
                }
                i=end;
            }
            return Status::Ok;
        };
        if (s.identity!=Identity::ExactPosition) {
            const auto status=group(false); if (status!=Status::Ok) return status;
        }
        if (s.identity!=Identity::Indexed) {
            const auto status=group(true); if (status!=Status::Ok) return status;
        }
        if (cancelled && cancelled()) return Status::Cancelled;
        output=std::move(c);
        return Status::Ok;
    } catch (const CancelledSort&) { return Status::Cancelled; } catch (const std::bad_alloc&) { return Status::Budget; }
}

Status Solve(const SourceTopology& s, const Cache& c, Mode mode, unsigned angleDeg,
             const ReadVertex& importedNormal, size_t byteBudget,
             std::vector<CornerNormal>& output, const Cancel& cancelled) {
    const size_t n=s.corners.size();
    if (mode==Mode::Original || mode>Mode::Angle || angleDeg>180 || !importedNormal ||
        !n || n>=kMissing || c.cornerFaces.size()!=n || c.weights.size()!=n || c.faceNormals.size()!=s.faces.size()) return Status::Invalid;
    if (!Charge(byteBudget,output) || n>byteBudget/96u) return Status::Budget;
    if (cancelled && cancelled()) return Status::Cancelled;
    try {
        DisjointSet fans(n);
        if (mode!=Mode::Flat) {
            const double threshold=std::cos(static_cast<double>(angleDeg)*kPi/180.0);
            for (size_t i=0; i<c.links.size(); ++i) {
                if (Stop(cancelled,i)) return Status::Cancelled;
                const auto& l=c.links[i];
                if (l.a>=n || l.b>=n || l.c>=n || l.d>=n) return Status::Invalid;
                if (mode==Mode::Smooth || l.cosine>=threshold-1e-7) {
                    fans.Join(l.a,l.b); fans.Join(l.c,l.d);
                }
            }
        }
        std::vector<Position> sum(n);
        std::vector<double> total(n);
        for (size_t i=0; i<n; ++i) {
            if (Stop(cancelled,i)) return Status::Cancelled;
            const auto face=c.cornerFaces[i];
            if (face>=c.faceNormals.size()) return Status::Invalid;
            const auto root=fans.Root(static_cast<uint32_t>(i));
            sum[root]=Add(sum[root],Scale(c.faceNormals[face],c.weights[i]));
            total[root]+=c.weights[i];
        }
        std::vector<CornerNormal> result(n);
        for (size_t i=0; i<n; ++i) {
            if (Stop(cancelled,i)) return Status::Cancelled;
            const auto face=c.cornerFaces[i],root=fans.Root(static_cast<uint32_t>(i));
            const auto faceNormal=c.faceNormals[face];
            Position normal=faceNormal;
            uint32_t fan=static_cast<uint32_t>(i);
            if (mode==Mode::Flat && !IsZero(normal)) fan=s.faces[face].begin;
            if (mode!=Mode::Flat && total[root]>0 && Dot(sum[root],sum[root])>1e-24*total[root]*total[root]) {
                normal=Unit(sum[root]); fan=root;
            }
            if (IsZero(normal)) normal=Unit(importedNormal(s.corners[i].renderIndex));
            if (IsZero(normal)) normal={0,1,0};
            result[i]={normal,fan};
        }
        if (cancelled && cancelled()) return Status::Cancelled;
        output=std::move(result);
        return Status::Ok;
    } catch (const std::bad_alloc&) { return Status::Budget; }
}
Status BuildRemap(const SourceTopology& s, const std::vector<CornerNormal>& normals,
                  size_t originalVertexCount, const std::vector<uint32_t>& originalIndices,
                  const std::vector<uint32_t>& originalWireIndices,
                  const ReadVertex& position, const ReadUV& uv, const ReadNormalUVSet& normalUVSet,
                  size_t maxVertices, size_t byteBudget, Remap& output, const Cancel& cancelled) {
    const size_t n=originalIndices.size();
    if (!n || n>=kMissing || n%3 || originalWireIndices.size()%2 || !originalVertexCount ||
        originalVertexCount>=kMissing || maxVertices>=kMissing || !position || !uv || !normalUVSet ||
        s.triangleCorners.size()!=n || normals.size()!=s.corners.size()) return Status::Invalid;
    // Include sort records, remap output and reverse lookup. Use subtraction
    // after division to keep all admission arithmetic overflow safe.
    if (!Charge(byteBudget,output.vertices) || !Charge(byteBudget,output.indices) ||
        !Charge(byteBudget,output.wireIndices) || n>byteBudget/256u) return Status::Budget;
    byteBudget-=n*256u;
    if (originalVertexCount>byteBudget/sizeof(uint32_t)) return Status::Budget;
    byteBudget-=originalVertexCount*sizeof(uint32_t);
    if (originalWireIndices.size()>byteBudget/(sizeof(uint32_t)+sizeof(RemappedVertex))) return Status::Budget;
    if (cancelled && cancelled()) return Status::Cancelled;
    struct Entry {
        uint32_t original, fallbackOriginal, fan, triangleCorner;
        unsigned uvSet;
        int handedness;
        Position pos;
        TexCoord uv0, uv1;
        Position tangent, bitangent;
    };
    const auto canon = [](double v) -> double { return v == 0.0 ? 0.0 : v; };
    const auto key=[](const Entry& e) {
        return std::make_tuple(e.fan,e.fallbackOriginal,e.pos,e.uv0,e.uv1,e.uvSet,e.handedness);
    };
    const auto makeTangent=[](Position normal, Position tangent, Position bitangent, int defaultHand) {
        tangent=Unit(Sub(tangent,Scale(normal,Dot(normal,tangent))));
        if (IsZero(tangent)) {
            const Position axis=std::abs(normal[1])<0.95 ? Position{0,1,0} : Position{1,0,0};
            tangent=Unit(Cross(axis,normal));
        }
        const double hand=Dot(Cross(normal,tangent),bitangent);
        return std::array<double,4>{tangent[0],tangent[1],tangent[2],
            std::isfinite(hand) && hand!=0 ? (hand<0 ? -1.0 : 1.0) : static_cast<double>(defaultHand)};
    };
    try {
        std::vector<Entry> entries;
        entries.reserve(n);
        for (size_t i=0;i<n;i+=3) {
            if (Stop(cancelled,i)) return Status::Cancelled;
            const unsigned uvSet=normalUVSet(i/3);
            if (uvSet>1) return Status::Invalid;
            Position p[3]; TexCoord u0[3], u1[3], t[3]; uint32_t sc[3];
            for (size_t j=0;j<3;++j) {
                const auto ix=originalIndices[i+j]; sc[j]=s.triangleCorners[i+j];
                if (ix>=originalVertexCount || sc[j]>=normals.size() || s.corners[sc[j]].renderIndex!=ix ||
                    IsZero(Unit(normals[sc[j]].normal))) return Status::Invalid;
                p[j]=position(ix); u0[j]=uv(ix,0u); u1[j]=uv(ix,1u);
                t[j]=uvSet==1u ? u1[j] : u0[j];
            }
            const auto e1=Sub(p[1],p[0]), e2=Sub(p[2],p[0]);
            const double u1d=t[1][0]-t[0][0], u2d=t[2][0]-t[0][0], v1d=t[1][1]-t[0][1], v2d=t[2][1]-t[0][1];
            const double det=u1d*v2d-u2d*v1d;
            Position tangent{},bitangent{};
            if (std::isfinite(det) && std::abs(det)>1e-12) {
                tangent=Scale(Sub(Scale(e1,v2d),Scale(e2,v1d)),1.0/det);
                bitangent=Scale(Sub(Scale(e2,u1d),Scale(e1,u2d)),1.0/det);
                if (!Finite(tangent) || !Finite(bitangent)) tangent=bitangent={};
            }
            for (size_t j=0;j<3;++j) {
                const auto& cn=normals[sc[j]];
                const double sign=Dot(Cross(cn.normal,tangent),bitangent);
                const bool allFinite = Finite(p[j]) &&
                    std::isfinite(u0[j][0]) && std::isfinite(u0[j][1]) &&
                    std::isfinite(u1[j][0]) && std::isfinite(u1[j][1]);
                const uint32_t fallbackOriginal = allFinite ? kMissing : originalIndices[i+j];
                const Position cPos = allFinite
                    ? Position{canon(p[j][0]), canon(p[j][1]), canon(p[j][2])}
                    : Position{};
                const TexCoord cUv0 = allFinite
                    ? TexCoord{canon(u0[j][0]), canon(u0[j][1])}
                    : TexCoord{};
                const TexCoord cUv1 = allFinite
                    ? TexCoord{canon(u1[j][0]), canon(u1[j][1])}
                    : TexCoord{};
                entries.push_back({originalIndices[i+j],fallbackOriginal,cn.fan,static_cast<uint32_t>(i+j),
                    uvSet,sign<0 ? -1 : 1,cPos,cUv0,cUv1,tangent,bitangent});
            }
        }
        SortCheckpoint checkpoint{cancelled};
        std::sort(entries.begin(),entries.end(),[&](const Entry& a,const Entry& b) {
            checkpoint.Check();
            if (key(a)!=key(b)) return key(a)<key(b);
            return a.triangleCorner<b.triangleCorner;
        });
        Remap r;
        // Include wire-only endpoints in the reservation so vector growth
        // cannot transiently exceed the admitted vertex allocation.
        r.vertices.reserve(std::min(n,maxVertices)+std::min(originalWireIndices.size(),maxVertices-std::min(n,maxVertices)));
        r.indices.resize(n);
        std::vector<uint32_t> first(originalVertexCount,kMissing);
        for (size_t i=0;i<entries.size();) {
            if (cancelled && cancelled()) return Status::Cancelled;
            const auto& e=entries[i];
            const Position normal=Unit(normals[s.triangleCorners[e.triangleCorner]].normal);
            Position tangent{},bitangent{};
            const auto index=static_cast<uint32_t>(r.vertices.size());
            if (index>=maxVertices) return Status::Budget;
            size_t j=i;
            for (;j<entries.size() && key(entries[j])==key(e);++j) {
                if (Stop(cancelled,j)) return Status::Cancelled;
                const auto& q=entries[j];
                if (first[q.original]==kMissing) first[q.original]=index;
                const auto qNormal=Unit(normals[s.triangleCorners[q.triangleCorner]].normal);
                if (Dot(normal,qNormal)<1.0-1e-10) return Status::Invalid;
                tangent=Add(tangent,q.tangent);bitangent=Add(bitangent,q.bitangent);
                r.indices[q.triangleCorner]=index;
            }
            r.vertices.push_back({e.original,normal,makeTangent(normal,tangent,bitangent,e.handedness)});
            i=j;
        }
        // Preserve original polygon boundary list (including its dedup/order).
        // A wire endpoint need not have participated in triangulation (e.g. a
        // collinear polygon vertex). Its position is the only wire attribute.
        r.wireIndices.reserve(originalWireIndices.size());
        for (size_t i=0;i<originalWireIndices.size();++i) {
            if (Stop(cancelled,i)) return Status::Cancelled;
            const auto old=originalWireIndices[i];
            if (old>=originalVertexCount) return Status::Invalid;
            if (first[old]==kMissing) {
                if (r.vertices.size()>=maxVertices) return Status::Budget;
                first[old]=static_cast<uint32_t>(r.vertices.size());
                r.vertices.push_back({old,{0,1,0},{1,0,0,1}});
            }
            r.wireIndices.push_back(first[old]);
        }
        if (cancelled && cancelled()) return Status::Cancelled;
        output=std::move(r);
        return Status::Ok;
    } catch (const CancelledSort&) { return Status::Cancelled; } catch (const std::bad_alloc&) { return Status::Budget; }
}
} // namespace qiewer::preview::shading
