/* Independent-path structure-of-arrays implementation of viable_plan.
 * Keep the per-lane arithmetic order of the scalar reference. Selection uses
 * indices, not repeated copies of the complete state. All scratch is local. */
static int viable_plan_overlap(const sdm7_coeff *c,const sdm7_viability *p,const double s[7],const double *x,double dc,const sdm7_stats *r,uint64_t *result){
    enum { N=2*VMAX_W };
    double st[7][VMAX_W],acc[VMAX_W],ds[VMAX_W];uint64_t bits[VMAX_W],upper[VMAX_W];uint32_t hist[VMAX_W];
    double child[7][N],qv[N],energy[N],cost[N],rank[N],dval[N];
    uint64_t cbits[N],cup[N];uint32_t chist[N];int order[N];
    double d=0.;for(int j=0;j<7;j++){st[j][0]=s[j];d=d+p->dc[j]*s[j];}
    ds[0]=d;acc[0]=0.;bits[0]=0;upper[0]=0;hist[0]=r->history;
    int n=1,w=p->width;
    for(int k=0;k<p->horizon;k++){
        const double input=x?x[k]:dc;int nc=2*n;
        /* Each lane derives one child; no horizontal reduction over paths. */
        for(int bit=0;bit<2;bit++){
            const double y=bit?1.:-1.;
            #pragma omp simd
            for(int j=0;j<n;j++){
            int i=j+bit*n;double q=input+(((st[0][j]+st[1][j])+st[3][j])+st[5][j]);
            double e=y-q,u=e,v=u+st[0][j];
            double t0=c->c[0][0]*u-c->c[0][2]*v;u=v;
            v=u+st[1][j];double t1=(c->c[1][0]*u-c->c[1][2]*v)+st[2][j];double t2=c->c[1][1]*u-c->c[1][3]*v;u=v;
            v=u+st[3][j];double t3=(c->c[2][0]*u-c->c[2][2]*v)+st[4][j];double t4=c->c[2][1]*u-c->c[2][3]*v;u=v;
            v=u+st[5][j];double t5=(c->c[3][0]*u-c->c[3][2]*v)+st[6][j];double t6=c->c[3][1]*u-c->c[3][3]*v;
            child[0][i]=t0;child[1][i]=t1;child[2][i]=t2;child[3][i]=t3;child[4][i]=t4;child[5][i]=t5;child[6][i]=t6;
            qv[i]=q;double dd=ds[j]+(y-input);dval[i]=dd;
            cost[i]=acc[j]+(e*e+p->dcpen*dd*dd);
            }
        }
        /* Exact scalar potential summation order, independent lanes. */
        #pragma omp simd
        for(int i=0;i<nc;i++){
            double v=0.;
            for(int j=0;j<7;j++){
                double a=0.;for(int l=j;l<7;l++)a=a+p->L[j][l]*child[l][i];
                v=v+a*a;
            }
            energy[i]=v;rank[i]=cost[i]+p->terminal*v;
        }
        int nb=0;
        for(int i=0;i<nc;i++){
            if(!isfinite(qv[i])||fabs(qv[i])>p->q_cap)continue;
            const unsigned bit=(unsigned)(i>=n);int j=i-(int)bit*n;
            uint32_t h=((hist[j]<<1)|bit)&0xfffffffU;
            if(r->samples+(uint64_t)k>=27){unsigned pop=__builtin_popcount(h);if(pop<4||pop>24)continue;}
            if(p->dc_cap>0.&&fabs(dval[i])>p->dc_cap)continue;
            if(!isfinite(energy[i])||(p->energy_cap>0.&&energy[i]>p->energy_cap)||!isfinite(rank[i]))continue;
            chist[i]=h;cbits[i]=bits[j]|(k<64?((uint64_t)bit<<k):0);cup[i]=upper[j]|(k>=64?((uint64_t)bit<<(k-64)):0);
            order[nb++]=i;
        }
        if(!nb){
#ifdef SDM7_DIAGNOSTIC
            int qr=0,dr=0,pr=0,er=0;double minq=INFINITY,mind=INFINITY;
            for(int i=0;i<nc;i++){int j=i%n;unsigned bit=i>=n;uint32_t hh=((hist[j]<<1)|bit)&0xfffffffU;unsigned pop=__builtin_popcount(hh);
            if(fabs(qv[i])<minq)minq=fabs(qv[i]);
            if(fabs(dval[i])<mind)mind=fabs(dval[i]);
            qr+=!isfinite(qv[i])||fabs(qv[i])>p->q_cap;dr+=p->dc_cap>0.&&fabs(dval[i])>p->dc_cap;pr+=r->samples+(uint64_t)k>=27&&(pop<4||pop>24);er+=!isfinite(energy[i])||(p->energy_cap>0.&&energy[i]>p->energy_cap)||!isfinite(rank[i]);}
            fprintf(stderr,"EXHAUST samples=%llu depth=%d children=%d q=%d dc=%d pop=%d energy=%d min_q=%.17g min_dc=%.17g start_dc=%.17g\n",(unsigned long long)r->samples,k,nc,qr,dr,pr,er,minq,mind,d);
#endif
            return 2;
        }
        /* Only the set of W smallest keys matters. Parent traversal order is
         * irrelevant: each path carries its own exact state and unique bits.
         * Partition by a strict total order (rank, unsigned code). */
        if(nb>w){
            int lo=0,hi=nb-1,target=w-1;
            while(lo<hi){
                int pivot=order[lo+(hi-lo)/2],i=lo,j=hi;
                while(i<=j){
                    while(i<=hi&&(rank[order[i]]<rank[pivot]||(rank[order[i]]==rank[pivot]&&(cup[order[i]]<cup[pivot]||(cup[order[i]]==cup[pivot]&&cbits[order[i]]<cbits[pivot])))))i++;
                    while(j>=lo&&(rank[order[j]]>rank[pivot]||(rank[order[j]]==rank[pivot]&&(cup[order[j]]>cup[pivot]||(cup[order[j]]==cup[pivot]&&cbits[order[j]]>cbits[pivot])))))j--;
                    if(i<=j){int t=order[i];order[i]=order[j];order[j]=t;i++;j--;}
                }
                if(target<=j)hi=j;else if(target>=i)lo=i;else break;
            }
            nb=w;
        }
        n=nb;
        if(k==p->horizon-1){
            int best=order[0];
            for(int i=1;i<n;i++){int j=order[i];if(rank[j]<rank[best]||(rank[j]==rank[best]&&(cup[j]<cup[best]||(cup[j]==cup[best]&&cbits[j]<cbits[best]))))best=j;}
            *result=cbits[best];return 0;
        }
        for(int i=0;i<n;i++){
            int j=order[i];for(int l=0;l<7;l++)st[l][i]=child[l][j];
            acc[i]=cost[j];ds[i]=dval[j];bits[i]=cbits[j];upper[i]=cup[j];hist[i]=chist[j];
        }
    }
    return 2;
}
