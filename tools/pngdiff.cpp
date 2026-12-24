// pngdiff a.png b.png : prints count of pixels differing by > 8 in any channel and max diff
#include <cstdio>
#include <cstdlib>
#include "../src/util/fileio.h"
#include "../src/util/png.h"
int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string a, b;
    fio::ReadFile(argv[1], a);
    fio::ReadFile(argv[2], b);
    std::vector<uint8_t> pa, pb;
    int wa, ha, wb, hb;
    if (!png::Decode(a, pa, wa, ha) || !png::Decode(b, pb, wb, hb) || wa != wb || ha != hb) { printf("SIZE/DECODE MISMATCH\n"); return 1; }
    long bad = 0; int mx = 0;
    for (size_t i = 0; i < pa.size(); i += 4) {
        int d = 0;
        for (int k = 0; k < 3; k++) d = std::max(d, abs(pa[i + k] - pb[i + k]));
        if (d > mx) mx = d;
        if (d > 8) bad++;
    }
    printf("%ld %d\n", bad, mx);
    return 0;
}
