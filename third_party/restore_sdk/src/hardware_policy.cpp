#include "hardware_policy.h"
#include <opencv2/core.hpp>
#include <opencv2/core/ocl.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/photo.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace restore::hardware {
namespace {
using Clock = std::chrono::steady_clock;
constexpr int kPolicyVersion = 2;
constexpr double kMeaningfulWin = 0.90;
struct CpuSetEntry { std::uint16_t group=0; unsigned char logical_processor=0; unsigned char efficiency_class=0; };
std::string getenvString(const char* key){const char* v=std::getenv(key);return v?std::string(v):std::string();}
std::uint64_t fnv1a64(const std::string&s){std::uint64_t h=1469598103934665603ull;for(unsigned char c:s){h^=c;h*=1099511628211ull;}return h;}
std::string hex64(std::uint64_t v){std::ostringstream os;os<<std::hex<<std::setw(16)<<std::setfill('0')<<v;return os.str();}
std::filesystem::path cachePath(){
#ifdef _WIN32
    const std::string local=getenvString("LOCALAPPDATA");if(!local.empty())return std::filesystem::path(local)/"RestoreCpp"/"performance_profile_v2.txt";
#endif
    std::error_code ec;auto p=std::filesystem::temp_directory_path(ec);if(ec)p=std::filesystem::current_path(ec);return p/"RestoreCpp"/"performance_profile_v2.txt";
}
std::vector<CpuSetEntry> cpuSets(){std::vector<CpuSetEntry> out;
#ifdef _WIN32
    ULONG need=0;(void)GetSystemCpuSetInformation(nullptr,0,&need,nullptr,0);if(need<8)return out;std::vector<unsigned char>buf(static_cast<std::size_t>(need));ULONG got=0;if(!GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf.data()),need,&got,nullptr,0))return out;std::size_t off=0;while(off<got){if(got-off<8){out.clear();return out;}auto*info=reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf.data()+off);if(info->Size<8||off+info->Size>got){out.clear();return out;}if(info->Type==CpuSetInformation)out.push_back({info->CpuSet.Group,info->CpuSet.LogicalProcessorIndex,info->CpuSet.EfficiencyClass});off+=info->Size;}
#endif
    return out;}
void detectTopology(HardwareProfile&p){p.logical_processors=std::max(1,cv::getNumberOfCPUs());const auto sets=cpuSets();if(sets.empty())return;unsigned char minEff=sets.front().efficiency_class,maxEff=minEff;for(const auto&e:sets){minEff=std::min(minEff,e.efficiency_class);maxEff=std::max(maxEff,e.efficiency_class);}p.hybrid_cpu=maxEff!=minEff;if(!p.hybrid_cpu)return;constexpr std::size_t bits=sizeof(std::uintptr_t)*8;std::uintptr_t mask=0;int threads=0;for(const auto&e:sets){if(e.group!=0||e.logical_processor>=bits){mask=0;threads=0;break;}if(e.efficiency_class==maxEff){mask|=(std::uintptr_t(1)<<e.logical_processor);++threads;}}
#ifdef _WIN32
    if(mask){DWORD_PTR current=0,system=0;if(GetProcessAffinityMask(GetCurrentProcess(),&current,&system))mask&=static_cast<std::uintptr_t>(current);threads=0;for(std::uintptr_t x=mask;x;x>>=1)threads+=static_cast<int>(x&1u);}
#endif
    p.performance_affinity_mask=mask;p.performance_threads=threads;}
void detectOpenCl(HardwareProfile&p){p.opencl_available=cv::ocl::haveOpenCL();if(!p.opencl_available)return;const bool old=cv::ocl::useOpenCL();cv::ocl::setUseOpenCL(true);if(!cv::ocl::useOpenCL()){p.opencl_available=false;cv::ocl::setUseOpenCL(old);return;}try{const cv::ocl::Device d=cv::ocl::Device::getDefault();p.opencl_device=d.vendorName()+"|"+d.name()+"|"+d.driverVersion()+"|"+d.version();}catch(...){p.opencl_device="OpenCL Device";}cv::ocl::setUseOpenCL(old);}
std::string makeFingerprint(const HardwareProfile&p){std::ostringstream os;os<<"policy="<<kPolicyVersion<<";cpu="<<getenvString("PROCESSOR_IDENTIFIER")<<";arch="<<getenvString("PROCESSOR_ARCHITECTURE")<<";logical="<<p.logical_processors<<";hybrid="<<p.hybrid_cpu<<";perfthreads="<<p.performance_threads<<";perfmask="<<p.performance_affinity_mask<<";ocl="<<p.opencl_available<<";device="<<p.opencl_device;return hex64(fnv1a64(os.str()));}
bool loadCache(const HardwareProfile&detected,HardwareProfile&p){std::ifstream f(cachePath(),std::ios::binary);if(!f)return false;std::string line,fingerprint,guided,chroma;int version=0,threads=0;while(std::getline(f,line)){const auto at=line.find('=');if(at==std::string::npos)continue;const auto k=line.substr(0,at),v=line.substr(at+1);if(k=="version")version=std::atoi(v.c_str());else if(k=="fingerprint")fingerprint=v;else if(k=="threads")threads=std::atoi(v.c_str());else if(k=="guided")guided=v;else if(k=="chroma")chroma=v;}if(version!=kPolicyVersion||fingerprint!=detected.fingerprint||threads<=0)return false;p=detected;p.preferred_threads=std::clamp(threads,1,std::max(1,detected.logical_processors));p.auto_guided_opencl=detected.opencl_available&&guided=="opencl";p.auto_chroma_opencl=detected.opencl_available&&chroma=="opencl";p.cache_hit=true;return true;}
void saveCache(const HardwareProfile&p){try{const auto path=cachePath();std::error_code ec;std::filesystem::create_directories(path.parent_path(),ec);if(ec)return;const auto tmp=path.string()+".tmp";std::ofstream f(tmp,std::ios::binary|std::ios::trunc);if(!f)return;f<<"version="<<kPolicyVersion<<'\n'<<"fingerprint="<<p.fingerprint<<'\n'<<"threads="<<p.preferred_threads<<'\n'<<"guided="<<(p.auto_guided_opencl?"opencl":"cpu")<<'\n'<<"chroma="<<(p.auto_chroma_opencl?"opencl":"cpu")<<'\n';f.close();if(!f)return;std::filesystem::rename(tmp,path,ec);if(ec){std::filesystem::remove(path,ec);ec.clear();std::filesystem::rename(tmp,path,ec);}}catch(...){}}

double benchCpuKernel(int threads){const int old=cv::getNumThreads();cv::setNumThreads(std::max(1,threads));cv::Mat src(1024,1536,CV_32FC1);cv::randu(src,0.0f,1.0f);cv::Mat dst;cv::GaussianBlur(src,dst,cv::Size(),4.2,4.2,cv::BORDER_DEFAULT);const auto t0=Clock::now();for(int i=0;i<3;++i)cv::GaussianBlur(src,dst,cv::Size(),4.2,4.2,cv::BORDER_DEFAULT);const double ms=std::chrono::duration<double,std::milli>(Clock::now()-t0).count();cv::setNumThreads(old);return ms;}
int calibrateThreads(const HardwareProfile&p){const int ceiling=p.hybrid_cpu&&p.performance_threads>0?p.performance_threads:p.logical_processors;std::vector<int>c{1,std::max(1,ceiling/2),std::max(1,(ceiling*3)/4),ceiling};std::sort(c.begin(),c.end());c.erase(std::unique(c.begin(),c.end()),c.end());int best=std::max(1,ceiling);double bestMs=std::numeric_limits<double>::infinity();for(int n:c){const double a=benchCpuKernel(n),b=benchCpuKernel(n),ms=std::min(a,b);if(ms<bestMs*.985||(std::abs(ms-bestMs)<=bestMs*.015&&n<best)){bestMs=ms;best=n;}}return best;}
double benchGuidedLikeCpu(){cv::Mat I(768,1024,CV_32F),P(768,1024,CV_32F);cv::randu(I,0,1);cv::randu(P,-2,2);cv::Mat meanI,meanP,corrI,corrIP,varI,covIP,A,B,meanA,meanB,tmp,q;cv::boxFilter(I,meanI,-1,{25,25});cv::boxFilter(P,meanP,-1,{25,25});cv::multiply(I,I,tmp);cv::boxFilter(tmp,corrI,-1,{25,25});cv::multiply(I,P,tmp);cv::boxFilter(tmp,corrIP,-1,{25,25});const auto t0=Clock::now();for(int r=0;r<2;++r){cv::multiply(meanI,meanI,tmp);cv::subtract(corrI,tmp,varI);cv::add(varI,18.0f,varI);cv::multiply(meanI,meanP,tmp);cv::subtract(corrIP,tmp,covIP);cv::divide(covIP,varI,A);cv::multiply(A,meanI,tmp);cv::subtract(meanP,tmp,B);cv::boxFilter(A,meanA,-1,{25,25});cv::boxFilter(B,meanB,-1,{25,25});cv::multiply(meanA,I,tmp);cv::add(tmp,meanB,q);}return std::chrono::duration<double,std::milli>(Clock::now()-t0).count();}
double benchGuidedLikeOpenCl(){cv::Mat hI(768,1024,CV_32F),hP(768,1024,CV_32F);cv::randu(hI,0,1);cv::randu(hP,-2,2);const auto t0=Clock::now();cv::UMat I,P,meanI,meanP,corrI,corrIP,varI,covIP,A,B,meanA,meanB,tmp,q;hI.copyTo(I);hP.copyTo(P);cv::boxFilter(I,meanI,-1,{25,25});cv::boxFilter(P,meanP,-1,{25,25});cv::multiply(I,I,tmp);cv::boxFilter(tmp,corrI,-1,{25,25});cv::multiply(I,P,tmp);cv::boxFilter(tmp,corrIP,-1,{25,25});for(int r=0;r<2;++r){cv::multiply(meanI,meanI,tmp);cv::subtract(corrI,tmp,varI);cv::add(varI,18.0f,varI);cv::multiply(meanI,meanP,tmp);cv::subtract(corrIP,tmp,covIP);cv::divide(covIP,varI,A);cv::multiply(A,meanI,tmp);cv::subtract(meanP,tmp,B);cv::boxFilter(A,meanA,-1,{25,25});cv::boxFilter(B,meanB,-1,{25,25});cv::multiply(meanA,I,tmp);cv::add(tmp,meanB,q);}cv::Mat sink;q.copyTo(sink);return std::chrono::duration<double,std::milli>(Clock::now()-t0).count();}
double benchChromaCpu(){cv::Mat y(360,640,CV_8U);cv::randu(y,0,255);cv::Mat out;const auto t0=Clock::now();cv::fastNlMeansDenoising(y,out,7.0f,7,17);return std::chrono::duration<double,std::milli>(Clock::now()-t0).count();}
double benchChromaOpenCl(){cv::Mat y(360,640,CV_8U);cv::randu(y,0,255);const auto t0=Clock::now();cv::UMat u,out;y.copyTo(u);cv::fastNlMeansDenoising(u,out,7.0f,7,17);cv::Mat sink;out.copyTo(sink);return std::chrono::duration<double,std::milli>(Clock::now()-t0).count();}
void calibrateBackends(HardwareProfile&p){if(!p.opencl_available)return;const bool old=cv::ocl::useOpenCL();cv::ocl::setUseOpenCL(false);const double gcpu=benchGuidedLikeCpu(),ccpu=benchChromaCpu();cv::ocl::setUseOpenCL(true);if(cv::ocl::useOpenCL()){const double gocl=benchGuidedLikeOpenCl(),cocl=benchChromaOpenCl();p.auto_guided_opencl=gocl<gcpu*kMeaningfulWin;p.auto_chroma_opencl=cocl<ccpu*kMeaningfulWin;}cv::ocl::setUseOpenCL(old);}
HardwareProfile buildProfile(){HardwareProfile p;detectTopology(p);detectOpenCl(p);p.fingerprint=makeFingerprint(p);HardwareProfile cached;if(loadCache(p,cached))return cached;p.preferred_threads=(p.hybrid_cpu&&p.performance_threads>0)?p.performance_threads:calibrateThreads(p);cv::setNumThreads(std::max(1,p.preferred_threads));calibrateBackends(p);saveCache(p);return p;}
const HardwareProfile& profileStorage(){static const HardwareProfile p=[](){HardwareProfile x=buildProfile();cv::setNumThreads(std::max(1,x.preferred_threads));return x;}();return p;}
}
const HardwareProfile& initializePerformancePolicy(){return profileStorage();}
bool shouldUseOpenClForGuided(std::size_t pixels){const auto&p=profileStorage();return p.opencl_available&&p.auto_guided_opencl&&pixels>=1000000;}
bool shouldUseOpenClForChroma(std::size_t pixels){const auto&p=profileStorage();return p.opencl_available&&p.auto_chroma_opencl&&pixels>=500000;}
std::string adaptiveBackendLabel(){const auto&p=profileStorage();return (p.auto_guided_opencl||p.auto_chroma_opencl)?"auto-adaptive":"auto-adaptive-cpu";}
std::string adaptiveDeviceLabel(){const auto&p=profileStorage();std::ostringstream os;os<<"CPU threads="<<p.preferred_threads;if(p.hybrid_cpu)os<<" performance-class";if(p.auto_guided_opencl||p.auto_chroma_opencl)os<<" + "<<(p.opencl_device.empty()?"OpenCL":p.opencl_device);os<<(p.cache_hit?" [cached]":" [calibrated]");return os.str();}
} // namespace restore::hardware
