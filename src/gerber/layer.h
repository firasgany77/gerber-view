// Parsed layer data and the public parser API of the gerber module.
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "geom.h"

namespace gerber {

// A Gerber aperture (AD) or block aperture (AB).
struct Aperture {
    int D = 0;
    std::string Kind;   // C, R, O, P, macro name or "Block"
    std::string Desc;   // human readable description (mm)
    ShapeP shape;       // local shape, centred at 0,0
    bool Round = false; // circle without hole, usable for round strokes
    double Dia = 0;
    std::string Func;   // X2 .AperFunction
    int Uses = 0;
};

// An Excellon tool.
struct DrillTool {
    int T = 0;
    double Dia = 0;      // mm
    std::string Plated;  // "PTH", "NPTH" or ""
    int Hits = 0;
    int Slots = 0;
};

// How Excellon coordinates without a decimal point are interpreted.
struct DrillFormat {
    bool Metric = false;
    int Int = 2;
    int Dec = 4;
    // 'L' = leading zeros suppressed (Excellon "TZ"; parse from the right),
    // 'T' = trailing zeros suppressed (Excellon "LZ"; parse from the left).
    char Zeros = 'L';
    std::string String() const;
    bool operator==(const DrillFormat& o) const {
        return Metric == o.Metric && Int == o.Int && Dec == o.Dec && Zeros == o.Zeros;
    }
    bool operator!=(const DrillFormat& o) const { return !(*this == o); }
};

// The parts of an Allegro nc_param.txt we care about.
struct NCParam {
    bool HasFormat = false;
    int Int = 0, Dec = 0;
    bool HasUnits = false;
    bool Metric = false;
    bool HasZeros = false;
    char Zeros = 0;
};

struct DrillOptions {
    std::shared_ptr<DrillFormat> Override;  // user override (wins over everything)
    std::shared_ptr<NCParam> NC;            // nc_param.txt found next to the file
};

// A parsed Gerber or drill file.
struct Layer {
    std::string Path;
    std::string Name;
    bool IsDrill = false;
    std::vector<Prim> Prims;
    BBox Box;
    bool Negative = false;  // image polarity negative (deprecated IPNEG)

    std::map<int, std::shared_ptr<Aperture>> Apertures;
    std::map<int, std::shared_ptr<DrillTool>> Tools;

    std::string Units;   // "mm" / "inch" as found in the file
    std::string Format;  // coordinate format description
    std::string FileFunction;
    std::map<std::string, std::string> FileAttrs;
    std::vector<std::string> Warnings;
    std::string Generator;

    DrillFormat DrillFmt;  // effective drill number format (drill files)
    std::string DrillFmtSource;

    void Warn(const std::string& s);
    void Finish();
    std::map<Kind, int> Counts() const;
    std::vector<std::shared_ptr<Aperture>> ApertureList() const;  // sorted by D-code
    std::vector<std::shared_ptr<DrillTool>> ToolList() const;     // sorted by number
};
using LayerP = std::shared_ptr<Layer>;

LayerP ParseGerber(const std::string& data, const std::string& name);
LayerP ParseExcellon(const std::string& data, const std::string& name, const DrillOptions& opt);
std::shared_ptr<NCParam> ParseNCParam(const std::string& data);

// ---- detection / classification ----
enum class FileKind { Unknown, Gerber, Drill };
FileKind Sniff(const std::string& data);

enum class LayerType {
    Unknown, TopCopper, Inner, BottomCopper, TopMask, BottomMask, TopSilk, BottomSilk,
    TopPaste, BottomPaste, Outline, Drill, Mech
};
const char* LayerTypeShort(LayerType t);

struct Class {
    LayerType Type = LayerType::Unknown;
    int Inner = 0;  // inner layer number when known
    int Order() const;  // stacking key: larger = drawn on top
};
Class Classify(const Layer& l);
bool HasToken(const std::string& s, const std::vector<std::string>& words);

// ---- helpers shared between the parsers ----
std::string FmtMM(double v);
std::string DescribeStd(const std::string& kind, std::vector<double> p);
ShapeP ObroundShape(double w, double h);
std::vector<Pt> OutlinePoints(const ShapeP& s);

struct LetterVal {
    char letter;
    std::string val;
};
std::vector<LetterVal> SplitLetters(const std::string& s);

}  // namespace gerber
