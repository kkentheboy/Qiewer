#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <cstddef>
#include <cstring>
#include <functional>
#include <string_view>
#include <string>
#include <utility>
#include <vector>

namespace fasticc {
namespace jpeg_preview_detail {
struct XmlEdit { std::size_t first, last; std::string replacement; };
struct XmlAttribute { std::string_view name, value; std::size_t first, last, valueFirst; };
struct XmlFrame {
    std::string_view name;
    std::size_t first = 0, content = 0;
    bool suppressed = false, remove = false, scalar = false, complex = false, extendedLink = false;
    unsigned int value = 0;
    std::vector<std::pair<std::string_view, std::string_view>> namespaces;
};
inline bool XmlSpace(char c) noexcept { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
inline bool XmlNameChar(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') ||
        (u >= '0' && u <= '9') || c == '_' || c == ':' || c == '-' || c == '.' || u >= 128u;
}
inline std::pair<std::string_view, std::string_view> ExpandedName(
    std::string_view name, const std::vector<XmlFrame>& stack, bool attribute) {
    const auto colon = name.find(':');
    const auto prefix = colon == std::string_view::npos ? std::string_view{} : name.substr(0, colon);
    const auto local = colon == std::string_view::npos ? name : name.substr(colon + 1);
    if (prefix.empty() && attribute) return {{}, local};
    for (auto f = stack.rbegin(); f != stack.rend(); ++f)
        for (auto ns = f->namespaces.rbegin(); ns != f->namespaces.rend(); ++ns)
            if (ns->first == prefix) return {ns->second, local};
    return {{}, local};
}
// -1: unchanged; 0: remove; positive: replace scalar with authoritative value.
inline int PropertyAction(std::pair<std::string_view, std::string_view> name,
    unsigned int width, unsigned int height) noexcept {
    const auto& ns = name.first; const auto& local = name.second;
    const bool xmp = ns == "http://ns.adobe.com/xap/1.0/";
    const bool tiff = ns == "http://ns.adobe.com/tiff/1.0/";
    const bool exif = ns == "http://ns.adobe.com/exif/1.0/";
    const bool photoshop = ns == "http://ns.adobe.com/photoshop/1.0/";
    if ((xmp && (local == "Thumbnails" || local == "Thumbnail" || local == "PreviewImage")) ||
        (ns == "http://ns.adobe.com/xap/1.0/g/img/" && local == "image") ||
        ((exif || photoshop) && local == "PreviewImage") ||
        (ns == "http://ns.adobe.com/xmp/note/" && local == "HasExtendedXMP")) return 0;
    if (tiff && local == "Orientation") return width && height ? 1 : 0;
    if ((tiff && local == "ImageWidth") || (exif && local == "PixelXDimension"))
        return static_cast<int>(width);
    if ((tiff && local == "ImageLength") || (exif && local == "PixelYDimension"))
        return static_cast<int>(height);
    return -1;
}
// A bounded lexical editor for standard UTF-8 XMP packets. It does not expand
// entities, load external resources, or reserialize unrelated RDF properties.
// Complex edited properties are removed instead of retaining stale values.
inline bool RewriteStandardXmp(std::string_view xml, unsigned int width, unsigned int height,
    std::string& output, const std::map<std::string,std::string>* links = nullptr,
    std::vector<std::string>* usedLinks = nullptr) {
    std::vector<XmlFrame> stack;
    std::vector<XmlEdit> edits;
    std::size_t at = 0; bool sawRoot = false, closedRoot = false;
    const auto isLink = [](const auto& name) { return name.first == "http://ns.adobe.com/xmp/note/" && name.second == "HasExtendedXMP"; };
    const auto replaceLink = [&](std::string_view value) -> std::string {
        if (!links) return {};
        const auto it = links->find(std::string(value));
        if (it == links->end()) return {};
        if (usedLinks) usedLinks->push_back(it->first);
        return it->second;
    };
    const auto skipSpace = [&] { while (at < xml.size() && XmlSpace(xml[at])) ++at; };
    const auto readName = [&] {
        const auto first = at;
        while (at < xml.size() && XmlNameChar(xml[at])) ++at;
        return xml.substr(first, at - first);
    };
    while (at < xml.size()) {
        if (xml[at] != '<') {
            if (stack.empty() && !XmlSpace(xml[at]) && !(at < 3 && xml.substr(0,3) == "\xef\xbb\xbf")) return false;
            ++at; continue;
        }
        const std::size_t start = at;
        const auto special = [&](std::string_view prefix, std::string_view suffix) {
            if (xml.substr(at, prefix.size()) != prefix) return false;
            const auto end = xml.find(suffix, at + prefix.size());
            at = end == std::string_view::npos ? xml.size() + 1 : end + suffix.size();
            if (!stack.empty()) stack.back().complex = true;
            return true;
        };
        if (special("<!--", "-->") || special("<?", "?>") || special("<![CDATA[", "]]>")) {
            if (at > xml.size()) return false;
            continue;
        }
        if (xml.substr(at,2) == "<!") return false; // no DTD/entity declarations
        ++at;
        if (at < xml.size() && xml[at] == '/') {
            ++at; const auto name = readName(); skipSpace();
            if (stack.empty() || name != stack.back().name || at >= xml.size() || xml[at++] != '>') return false;
            const auto frame = std::move(stack.back()); stack.pop_back();
            if (!frame.suppressed) {
                if (frame.extendedLink) {
                    const auto value = frame.complex ? std::string{} : replaceLink(xml.substr(frame.content,start-frame.content));
                    if (value.empty()) edits.push_back({frame.first,at,{}});
                    else edits.push_back({frame.content,start,value});
                } else if (frame.remove || (frame.scalar && frame.complex)) edits.push_back({frame.first, at, {}});
                else if (frame.scalar) edits.push_back({frame.content, start, std::to_string(frame.value)});
            }
            if (stack.empty()) closedRoot = true;
            continue;
        }
        if (closedRoot || stack.size() >= 64u) return false;
        if (stack.empty()) sawRoot = true; else stack.back().complex = true;
        XmlFrame frame; frame.first = start; frame.name = readName();
        if (frame.name.empty()) return false;
        frame.suppressed = !stack.empty() && (stack.back().suppressed || stack.back().remove || stack.back().scalar);
        std::vector<XmlAttribute> attrs;
        bool selfClosing = false;
        for (;;) {
            const auto spaceStart = at; skipSpace();
            if (at >= xml.size()) return false;
            if (xml[at] == '>') { ++at; break; }
            if (xml.substr(at,2) == "/>") { at += 2; selfClosing = true; break; }
            if (spaceStart == at || attrs.size() >= 256u) return false;
            XmlAttribute attr{}; attr.first = spaceStart; attr.name = readName();
            if (attr.name.empty()) return false;
            skipSpace(); if (at >= xml.size() || xml[at++] != '=') return false;
            skipSpace(); if (at >= xml.size() || (xml[at] != '\'' && xml[at] != '"')) return false;
            const char quote = xml[at++]; attr.valueFirst = at;
            const auto end = xml.find(quote, at); if (end == std::string_view::npos) return false;
            attr.value = xml.substr(at, end-at); if (attr.value.find('<') != std::string_view::npos) return false;
            at = end+1; attr.last = at;
            if (attr.name == "xmlns" || attr.name.substr(0,6) == "xmlns:") {
                // Namespace escapes could conceal an edited property. Do not
                // retain a packet whose namespace bindings we cannot resolve.
                if (attr.value.find('&') != std::string_view::npos) return false;
                frame.namespaces.emplace_back(attr.name == "xmlns" ? std::string_view{} : attr.name.substr(6), attr.value);
            }
            if (std::any_of(attrs.begin(),attrs.end(),[&](const auto& old){return old.name==attr.name;})) return false;
            attrs.push_back(attr);
        }
        frame.content = at; stack.push_back(std::move(frame));
        auto& current = stack.back();
        if (!current.suppressed) {
            const auto expanded = ExpandedName(current.name,stack,false);
            const int action = PropertyAction(expanded,width,height);
            current.extendedLink = !selfClosing && isLink(expanded);
            current.remove = action == 0 || (selfClosing && action > 0);
            current.scalar = action > 0; current.value = action > 0 ? static_cast<unsigned int>(action) : 0u;
            if (!current.remove && !current.scalar) for (const auto& attr : attrs) {
                const auto expandedAttr = ExpandedName(attr.name,stack,true);
                const int a = PropertyAction(expandedAttr,width,height);
                if (isLink(expandedAttr)) {
                    const auto value = replaceLink(attr.value);
                    if (value.empty()) edits.push_back({attr.first,attr.last,{}});
                    else edits.push_back({attr.valueFirst,attr.valueFirst+attr.value.size(),value});
                } else if (a == 0) edits.push_back({attr.first,attr.last,{}});
                else if (a > 0) edits.push_back({attr.valueFirst,attr.valueFirst+attr.value.size(),std::to_string(a)});
            }
        }
        if (selfClosing) {
            if (!current.suppressed && current.remove) edits.push_back({start,at,{}});
            stack.pop_back(); if (stack.empty()) closedRoot = true;
        }
    }
    if (!sawRoot || !closedRoot || !stack.empty()) return false;
    std::sort(edits.begin(),edits.end(),[](const XmlEdit& a,const XmlEdit& b){return a.first<b.first;});
    output.clear(); std::size_t copied=0;
    for (const auto& edit:edits) {
        if (edit.first < copied || edit.last > xml.size()) return false;
        output.append(xml.substr(copied,edit.first-copied)); output.append(edit.replacement); copied=edit.last;
    }
    output.append(xml.substr(copied));
    return true;
}
inline bool SanitizeXmlPacket(unsigned char* p, std::size_t n, unsigned int width, unsigned int height,
    const std::map<std::string,std::string>* links = nullptr, std::vector<std::string>* used = nullptr) {
    const std::string_view xml(reinterpret_cast<const char*>(p),n);
    std::string result;
    std::vector<std::string> referenced;
    if (!RewriteStandardXmp(xml,width,height,result,links,&referenced)) return false;
    if (result.size() > xml.size()) {
        referenced.clear();
        if (!RewriteStandardXmp(xml,0u,0u,result,links,&referenced)) return false;
    }
    if (result.size() > xml.size()) return false;
    const auto end = result.rfind("<?xpacket end=");
    result.insert(end == std::string::npos ? result.size() : end, xml.size()-result.size(), ' ');
    std::memcpy(p,result.data(),result.size());
    if (used) used->insert(used->end(),referenced.begin(),referenced.end());
    return true;
}
inline constexpr char kStandardXmp[] = "http://ns.adobe.com/xap/1.0/";
inline constexpr char kExtendedXmp[] = "http://ns.adobe.com/xmp/extension/";
inline bool SanitizeStandardXmp(unsigned char* p, std::size_t n, unsigned int width, unsigned int height,
    const std::map<std::string,std::string>* links = nullptr, std::vector<std::string>* used = nullptr) {
    constexpr std::size_t header = sizeof(kStandardXmp);
    return n > header && p[header-1] == 0 && SanitizeXmlPacket(p+header,n-header,width,height,links,used);
}
// XMP's mandated MD5 is a packet identifier, not a security primitive.
inline std::string XmpDigest(std::string_view text) {
    constexpr std::uint32_t k[64] = {
        0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
        0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
        0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
        0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
        0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
        0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
        0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
        0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391};
    constexpr unsigned shifts[16]={7,12,17,22,5,9,14,20,4,11,16,23,6,10,15,21};
    std::string data(text); data.push_back(static_cast<char>(0x80u));
    while (data.size()%64u!=56u) data.push_back(0);
    const auto bits=static_cast<std::uint64_t>(text.size())*8u;
    for (unsigned i=0;i<8u;++i) data.push_back(static_cast<char>((bits>>(i*8u))&255u));
    std::uint32_t state[4]={0x67452301,0xefcdab89,0x98badcfe,0x10325476};
    for (std::size_t off=0;off<data.size();off+=64u) {
        std::uint32_t words[16]={};
        for (unsigned i=0;i<64u;++i) words[i/4u]|=static_cast<std::uint32_t>(static_cast<unsigned char>(data[off+i]))<<((i%4u)*8u);
        auto a=state[0],b=state[1],c=state[2],d=state[3];
        for (unsigned i=0;i<64u;++i) {
            std::uint32_t f=0; unsigned g=0;
            if (i<16u) { f=(b&c)|(~b&d);g=i; }
            else if (i<32u) { f=(d&b)|(~d&c);g=(5u*i+1u)%16u; }
            else if (i<48u) { f=b^c^d;g=(3u*i+5u)%16u; }
            else { f=c^(b|~d);g=(7u*i)%16u; }
            const auto shift=shifts[(i/16u)*4u+i%4u];
            const auto v=a+f+k[i]+words[g]; a=d;d=c;c=b;b+=(v<<shift)|(v>>(32u-shift));
        }
        state[0]+=a;state[1]+=b;state[2]+=c;state[3]+=d;
    }
    std::string digest; constexpr char hex[]="0123456789ABCDEF";
    for (auto v:state) for(unsigned i=0;i<4u;++i) {const auto b=(v>>(8u*i))&255u;digest+=hex[b>>4u];digest+=hex[b&15u];}
    return digest;
}
} // namespace jpeg_preview_detail
// Return true when the whole non-EXIF marker must be discarded. Preserve
// unrelated Photoshop resources; neutralize only its old thumbnail resources.
inline bool DiscardOrSanitizeJpegPreviewMarker(int marker, unsigned char* p, std::size_t n,
    unsigned int width = 0u, unsigned int height = 0u, bool xmpGroupHandled = false,
    const std::function<bool(unsigned char*,std::size_t)>& sanitizeExif = {}) noexcept {
    if (!p || !n) return false;
    const std::string_view bytes(reinterpret_cast<const char*>(p), n);
    if (marker == 0xe0u && bytes.substr(0,5) == std::string_view("JFXX\0",5)) return true;
    if (marker == 0xe1u) {
        if (bytes.substr(0,6) == std::string_view("Exif\0\0",6)) return false;
        // Extended XMP is a multi-segment, digest-addressed packet. Without
        // complete reassembly it cannot be edited safely. Strip its link from
        // the standard packet; retain valid standard RDF and EXIF metadata.
        if (bytes.find("http://ns.adobe.com/xmp/extension/") == 0) return !xmpGroupHandled;
        if (bytes.find("http://ns.adobe.com/xap/1.0/") == 0) {
            if (xmpGroupHandled) return false;
            try { return !jpeg_preview_detail::SanitizeStandardXmp(p,n,width,height); }
            catch (...) { return true; }
        }
    }
    if (marker != 0xedu || bytes.substr(0,14) != std::string_view("Photoshop 3.0\0",14)) return false;
    std::size_t at = 14;
    while (at < n) {
        if (n-at < 7 || std::memcmp(p+at,"8BIM",4) != 0) return true;
        const std::size_t id = (std::size_t(p[at+4]) << 8u) | p[at+5];
        const std::size_t nameBytes = (std::size_t(p[at+6]) + 2u) & ~std::size_t(1);
        if (nameBytes > n-at-6) return true;
        const std::size_t lengthAt = at + 6 + nameBytes;
        if (n-lengthAt < 4) return true;
        const std::size_t size = (std::size_t(p[lengthAt])<<24u) | (std::size_t(p[lengthAt+1])<<16u) |
            (std::size_t(p[lengthAt+2])<<8u) | p[lengthAt+3];
        const std::size_t dataAt = lengthAt+4;
        if (size > n-dataAt || (size & 1u) > n-dataAt-size) return true;
        bool discard = id == 0x0409u || id == 0x040cu;
        if (id == 0x0424u) { // Photoshop XMP resource, XML without the APP1 namespace header.
            try { discard = !jpeg_preview_detail::SanitizeXmlPacket(p+dataAt,size,width,height); }
            catch (...) { discard = true; }
        }
        if (id == 0x0422u || id == 0x0423u) { // Photoshop Exif data 1/3.
            try { discard = !sanitizeExif || !sanitizeExif(p+dataAt,size); }
            catch (...) { discard = true; }
        }
        if (discard) {
            // Keep marker offsets and the unrelated resources unchanged.
            p[at+4] = static_cast<unsigned char>(0xffu);
            p[at+5] = static_cast<unsigned char>(0xffu);
            std::fill(p+dataAt,p+dataAt+size,static_cast<unsigned char>(0u));
        }
        at = dataAt + size + (size & 1u);
    }
    return false;
}
// All APP1 packets must be considered together: extension chunks can arrive
// out of order. Keep original segment sizes, validate complete coverage and
// the old digest, sanitize once, then write the new digest into both carriers.
struct JpegXmpMarker { unsigned char* data; std::size_t size; bool discard = false; };
// A JPEG may contain APP segments between progressive scans. Visit every
// length-bearing marker, skipping stuffed bytes and restart markers in entropy.
// Report the EOI boundary so edited single-frame output cannot retain a hidden
// trailing image. The caller decides whether trailing data is acceptable.
template<class Visit>
bool VisitJpegSegments(unsigned char* data,std::size_t length,Visit visit,std::size_t* endOfImage=nullptr) {
    if(!data || length<4u || data[0]!=0xffu || data[1]!=0xd8u) return false;
    std::size_t at=2u;bool entropy=false;
    while(at<length) {
        if(entropy) {
            const auto* ff=static_cast<const unsigned char*>(std::memchr(data+at,0xff,length-at));
            if(!ff) return false;
            at=static_cast<std::size_t>(ff-data);
        } else if(data[at]!=0xffu) return false;
        while(at<length && data[at]==0xffu) ++at;
        if(at>=length) return false;
        auto* marker=data+at++;
        if(*marker==0u) {if(!entropy)return false;continue;}
        if(*marker>=0xd0u && *marker<=0xd7u) {if(!entropy)return false;continue;}
        if(*marker==0xd9u) {if(endOfImage)*endOfImage=at;return true;}
        if(*marker==0xd8u) return false;
        if(*marker==0x01u) continue;
        const bool wasEntropy=entropy;
        entropy=*marker==0xdau || (*marker==0xdcu && wasEntropy);
        if(length-at<2u) return false;
        const std::size_t size=(std::size_t(data[at])<<8u)|data[at+1u];
        if(size<2u || size>length-at) return false;
        if(!visit(*marker,data+at+2u,size-2u)) return false;
        at+=size;
    }
    return false;
}
inline bool IsJpegXmpMarker(int marker, const unsigned char* p, std::size_t n) noexcept {
    if (marker != 0xe1 || !p) return false;
    const std::string_view s(reinterpret_cast<const char*>(p),n);
    return s.find(jpeg_preview_detail::kStandardXmp)==0 || s.find(jpeg_preview_detail::kExtendedXmp)==0;
}
inline void SanitizeJpegXmpGroup(std::vector<JpegXmpMarker>& markers, unsigned int width, unsigned int height) noexcept {
    using namespace jpeg_preview_detail;
    for (auto& m:markers) m.discard=true;
    try {
        constexpr std::size_t header=sizeof(kExtendedXmp), prefix=header+40u, limit=16u*1024u*1024u;
        struct Chunk { std::size_t marker, offset, size; };
        struct Group { std::size_t total=0; bool invalid=false; std::vector<Chunk> chunks; std::string xml; };
        std::map<std::string,Group> groups;
        std::map<std::string,std::string> links;
        std::vector<std::string> used;
        const auto read32=[](const unsigned char* p) { return (std::uint32_t(p[0])<<24u)|(std::uint32_t(p[1])<<16u)|(std::uint32_t(p[2])<<8u)|p[3]; };
        std::size_t budget=0;
        for (std::size_t i=0;i<markers.size();++i) {
            const auto& m=markers[i];
            if (m.size<=prefix || std::memcmp(m.data,kExtendedXmp,header)!=0) continue;
            const std::string digest(reinterpret_cast<const char*>(m.data+header),32u);
            if (digest.find_first_not_of("0123456789ABCDEF")!=std::string::npos) continue;
            const std::size_t total=read32(m.data+header+32u), offset=read32(m.data+header+36u), size=m.size-prefix;
            auto& g=groups[digest];
            if (!total || total>limit || offset>total || size>total-offset || (g.total && g.total!=total)) {g.invalid=true;continue;}
            if (!g.total) {if (total>limit-budget) {g.invalid=true;continue;} budget+=total;g.total=total;}
            g.chunks.push_back({i,offset,size});
        }
        for (auto& entry:groups) {
            auto& g=entry.second; if (g.invalid || !g.total) continue;
            std::sort(g.chunks.begin(),g.chunks.end(),[](const auto& a,const auto& b){return a.offset<b.offset;});
            std::size_t next=0;
            for (const auto& c:g.chunks) {if(c.offset!=next){g.invalid=true;break;}next+=c.size;}
            if(g.invalid || next!=g.total) continue;
            g.xml.resize(g.total);
            for(const auto& c:g.chunks) std::memcpy(g.xml.data()+c.offset,markers[c.marker].data+prefix,c.size);
            if(XmpDigest(g.xml)!=entry.first || !SanitizeXmlPacket(reinterpret_cast<unsigned char*>(g.xml.data()),g.xml.size(),width,height)) continue;
            links.emplace(entry.first,XmpDigest(g.xml));
        }
        for(auto& m:markers) if(m.size>sizeof(kStandardXmp) && std::memcmp(m.data,kStandardXmp,sizeof(kStandardXmp))==0)
            m.discard=!SanitizeStandardXmp(m.data,m.size,width,height,&links,&used);
        for(auto& entry:groups) {
            const auto link=links.find(entry.first);
            if(link==links.end() || std::find(used.begin(),used.end(),entry.first)==used.end()) continue;
            for(const auto& c:entry.second.chunks) {
                auto& m=markers[c.marker]; std::memcpy(m.data+header,link->second.data(),32u);
                std::memcpy(m.data+prefix,entry.second.xml.data()+c.offset,c.size);m.discard=false;
            }
        }
    } catch (...) { for(auto& m:markers) m.discard=true; }
}
} // namespace fasticc
