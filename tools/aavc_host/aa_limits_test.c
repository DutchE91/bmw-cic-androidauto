#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "aa_bank.h"
#include "aa_baseline.h"

int main(int argc, char **argv)
{
    aa_mem_t r = { AAVC_EXT_BYTES + 256, 128, 17, 1, 0x80100000u };
    aa_sps v = {0};
    uint8_t s[128], p[128];
    unsigned sn, pn;
    assert(aa_bank_address(&r) == 0x80100100u);
    r.attrs = 0; assert(!aa_bank_address(&r));
    r.attrs = 1; r.base++; assert(!aa_bank_address(&r));
    r.base = 0x81890000u; assert(!aa_bank_address(&r));
    r.base = 0x80100000u; r.size = 132; assert(!aa_bank_address(&r));
    assert(argc == 4 && scanf("%u %u", &sn, &pn) == 2 && sn <= 128 && pn <= 128);
    for (unsigned i=0; i<sn+pn; ++i) {
        unsigned b;
        assert(scanf("%x", &b) == 1);
        if (i<sn) s[i]=(uint8_t)b; else p[i-sn]=(uint8_t)b;
    }
    int ok = aa_baseline(s,sn,p,pn,&v);
    printf("Baseline %ux%u level %u refs %u valid=%d\n",v.w,v.h,v.level,v.refs,ok);
    if (ok != atoi(argv[3]) || v.w != (unsigned)atoi(argv[1]) || v.h != (unsigned)atoi(argv[2])) return 1;
    s[1] = 100;
    assert(!aa_baseline(s,sn,p,pn,&v));
    assert(!aa_baseline(s,0,p,0,&v));
    return 0;
}
