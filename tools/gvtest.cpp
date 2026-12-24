// Headless render test: gvtest [-o out.png] [-w W] [-h H] [-bw] [-zoom Z] files...
#include <chrono>
#include <cstdio>
#include <cstring>

#include "../src/gerber/layer.h"
#include "../src/render/render.h"
#include "../src/util/fileio.h"
#include "../src/util/png.h"
#include "../src/util/strutil.h"

int main(int argc, char** argv) {
    std::string out = "out.png";
    int w = 1200, h = 800;
    bool single = false;
    double zoom = 1;
    std::vector<std::string> files;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "-o" && i + 1 < argc) out = argv[++i];
        else if (a == "-w" && i + 1 < argc) w = atoi(argv[++i]);
        else if (a == "-h" && i + 1 < argc) h = atoi(argv[++i]);
        else if (a == "-bw") single = true;
        else if (a == "-zoom" && i + 1 < argc) zoom = atof(argv[++i]);
        else files.push_back(a);
    }
    static const render::RGBA palette[] = {{230, 80, 70}, {60, 130, 246}, {34, 197, 94}, {234, 179, 8},
                                           {168, 85, 247}, {240, 240, 240}, {6, 182, 212}};
    std::vector<gerber::LayerP> layers;
    gerber::BBox box;
    for (auto& f : files) {
        std::string data;
        fio::ReadFile(f, data);
        gerber::LayerP l;
        switch (gerber::Sniff(data)) {
            case gerber::FileKind::Gerber: l = gerber::ParseGerber(data, su::BaseName(f)); break;
            case gerber::FileKind::Drill: l = gerber::ParseExcellon(data, su::BaseName(f), {}); break;
            default: continue;
        }
        layers.push_back(l);
        box.AddBox(l->Box);
    }
    render::View v;
    v.W = w;
    v.H = h;
    auto c = box.Center();
    v.CX = c.X;
    v.CY = c.Y;
    v.PPM = 0.95 * std::min(double(w) / box.W(), double(h) / box.H()) * zoom;
    render::Image img(w, h);
    auto t0 = std::chrono::steady_clock::now();
    std::vector<std::vector<uint8_t>> covs(layers.size());
    std::vector<render::LayerPaint> paints;
    for (size_t i = 0; i < layers.size(); i++) {
        render::LayerCoverage(*layers[i], v, false, covs[i]);
        render::LayerPaint p;
        p.Cov = covs[i].data();
        p.Color = single ? render::RGBA(255, 255, 255) : palette[i % 7];
        p.Opacity = 0.85;
        paints.push_back(p);
    }
    auto t1 = std::chrono::steady_clock::now();
    render::Compose(img, {0, 0, w, h}, render::RGBA(0, 0, 0), paints);
    auto t2 = std::chrono::steady_clock::now();
    printf("raster %.1fms total %.1fms\n", std::chrono::duration<double, std::milli>(t1 - t0).count(),
           std::chrono::duration<double, std::milli>(t2 - t0).count());
    png::Write(out, img.Pix.data(), w, h, img.Stride);
    return 0;
}
