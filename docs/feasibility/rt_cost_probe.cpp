// Throwaway feasibility benchmark (NOT product code): shoebox stochastic ray tracing cost per bounce.
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <vector>
#include <chrono>
#include <thread>
#include <cstdlib>
constexpr int NB = 8;
struct V { double x, y, z; };
static inline uint64_t sm(uint64_t& s){ uint64_t z=(s+=0x9E3779B97F4A7C15ull); z=(z^(z>>30))*0xBF58476D1CE4E5B9ull; z=(z^(z>>27))*0x94D049BB133111EBull; return z^(z>>31);} 
static inline double u01(uint64_t& s){ return (sm(s)>>11)*(1.0/9007199254740992.0);} 
int main(int argc,char**argv){
  int rays=argc>1?atoi(argv[1]):65536, maxB=argc>2?atoi(argv[2]):128, threads=argc>3?atoi(argv[3]):1;
  const double dim[3]={12,9,4}; const V src{3,2,1.5}, rcv{8,6,1.7}; const double c=343, tmax=3.0, dt=0.001, rs=0.3, scat=0.2;
  double alpha[NB], m[NB]; for(int b=0;b<NB;b++){alpha[b]=0.03+0.01*b; m[b]=1e-4*(1<<b)*0.1;}
  int bins=int(tmax/dt)+1;
  std::vector<std::vector<float>> H(threads, std::vector<float>(size_t(bins)*NB*3,0.f));
  std::vector<uint64_t> bounces(threads,0);
  auto t0=std::chrono::steady_clock::now();
  std::vector<std::thread> th;
  for(int t=0;t<threads;t++) th.emplace_back([&,t]{
    auto& h=H[t]; uint64_t nb=0;
    for(int i=t;i<rays;i+=threads){
      uint64_t s=0x1234567ull*(i+1);
      double zc=1-2*u01(s), ph=6.283185307179586*u01(s), r=std::sqrt(1-zc*zc);
      double p[3]={src.x,src.y,src.z}, d[3]={r*std::cos(ph),r*std::sin(ph),zc};
      double w[NB]; for(double& x:w) x=1.0/rays; double len=0; bool lastSpec=true;
      for(int k=0;k<maxB;k++){
        double tm=1e30; int ax=0;
        for(int a=0;a<3;a++){ if(d[a]!=0){ double tt=((d[a]>0?dim[a]:0)-p[a])/d[a]; if(tt<tm){tm=tt;ax=a;} } }
        // receiver sphere test on this segment
        if(lastSpec){ double ox=rcv.x-p[0],oy=rcv.y-p[1],oz=rcv.z-p[2]; double tc=ox*d[0]+oy*d[1]+oz*d[2];
          double q=ox*ox+oy*oy+oz*oz-tc*tc; if(tc>0&&tc<tm&&q<rs*rs){ double chord=2*std::sqrt(rs*rs-q); double tt=(len+tc)/c; int bi=int(tt/dt);
            if(bi<bins){ double g=3*chord/(rs*rs*rs); for(int b=0;b<NB;b++){ float e=float(w[b]*g*std::exp(-m[b]*(len+tc))); h[(size_t(bi)*NB+b)*3]+=e; h[(size_t(bi)*NB+b)*3+1]+=e*0.5f; h[(size_t(bi)*NB+b)*3+2]+=e*0.5f; } } } }
        for(int a=0;a<3;a++) p[a]+=d[a]*tm; len+=tm; nb++;
        if(len/c>tmax) break;
        for(int b=0;b<NB;b++) w[b]*=(1-alpha[b]);
        // NEE (diffuse rain)
        { double ox=rcv.x-p[0],oy=rcv.y-p[1],oz=rcv.z-p[2]; double R2=ox*ox+oy*oy+oz*oz, R=std::sqrt(R2); double n=(d[ax]>0?-1.0:1.0); double o[3]={ox,oy,oz}; double cs=n*o[ax]/R;
          if(cs>0){ double tt=(len+R)/c; int bi=int(tt/dt); if(bi<bins){ double g=4*scat*cs/R2; double lat=oy/R; float gl=float(0.5*(1+0.8*lat)), gr=float(0.5*(1-0.8*lat));
            for(int b=0;b<NB;b++){ float e=float(w[b]*g*std::exp(-m[b]*(len+R))); h[(size_t(bi)*NB+b)*3]+=e; h[(size_t(bi)*NB+b)*3+1]+=e*gl; h[(size_t(bi)*NB+b)*3+2]+=e*gr; } } } }
        if(u01(s)<scat){ double u=u01(s), v=6.283185307179586*u01(s); double rr=std::sqrt(u), cz=std::sqrt(1-u); double nsg=(d[ax]>0?-1.0:1.0);
          int a1=(ax+1)%3,a2=(ax+2)%3; d[ax]=nsg*cz; d[a1]=rr*std::cos(v); d[a2]=rr*std::sin(v); lastSpec=false; }
        else { d[ax]=-d[ax]; lastSpec=true; }
        if(w[0]<1e-7/rays) break;
      }
    }
    bounces[t]=nb; });
  for(auto& x:th) x.join();
  double sec=std::chrono::duration<double>(std::chrono::steady_clock::now()-t0).count();
  uint64_t tot=0; for(auto x:bounces) tot+=x; double e=0; for(auto& h:H) for(size_t i=0;i<h.size();i+=3) e+=h[i];
  printf("rays=%d maxB=%d threads=%d  bounces=%llu  time=%.3fs  %.1f ns/bounce(wall)  energy=%.5f\n",rays,maxB,threads,(unsigned long long)tot,sec,sec/tot*1e9,e);
}
