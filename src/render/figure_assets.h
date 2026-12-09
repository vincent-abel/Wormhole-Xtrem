// The people of the crowd as modelled and textured figures, read from files: the cast built by
// tools/make_figures.py from MakeHuman's public-domain data. Each figure stands in the pose and follows
// the bones of the game's own skeleton (figure_mesh.h), so it moves like the figures built from code.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "render/figure_mesh.h"

namespace wx {

// A vertex of a figure read from a file carries a picture instead of one of the FigureMaterial values:
// its material is one of these plus the layer of the picture, and its u, v are where on the picture.
constexpr int kFigureTextured = 16;        // a layer of the small pictures (clothes, hair, eyes)
constexpr int kFigureTexturedLarge = 64;   // a layer of the large ones (skins)

struct FigureImage {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;             // rows from the top
};
// Reads a picture in the QOI format (qoiformat.org). False if the bytes are not one.
bool decodeQoi(const std::vector<uint8_t>& bytes, FigureImage& out);

// How a picture takes the colours of the person who wears it.
enum class FigureDye : uint8_t {
    None,      // as it is
    Cloth,     // the cloth of the colour `key` takes the colour of the person's top
    Hair,      // all of it takes the colour of the person's hair; `key` is the colour it has on average
};
// Reads a picture of the cast: a QOI file whose colours are kept on six bits and whose alpha on four,
// as small numbers (so that the file is small); they come out on the usual eight.
bool loadFigurePicture(const std::string& path, FigureImage& out);

struct FigureTexture {
    std::string file;                      // in the directory of the cast
    bool large = false;
    FigureDye dye = FigureDye::None;
    float key[3] = {0, 0, 0};              // as on a screen, 0..1
};
struct FigureModel {
    bool woman = false;
    double age = 0;                        // 0 young .. 1 old
    bool darkHair = false;                 // the hair is black or dark brown, never fair or red
    FigureMesh lods[kFigureLods];
};
struct FigureCast {
    std::vector<FigureTexture> textures;   // the layers of each size are in the order of this list
    std::vector<FigureModel> models;
};
// Reads `figures.wxf` in that directory. False, with the reason, if it is missing or damaged.
bool loadFigureCast(const std::string& directory, FigureCast& out, std::string& error);
bool readWholeFile(const std::string& path, std::vector<uint8_t>& out);

// Where the game's files are: `given` if it is not empty, else $WORMHOLE_ASSETS, else `assets` next to
// the program, one level above it, or in the current directory. Empty if none of them exists.
std::string findAssetsDirectory(const std::string& given);
// Where textures made ahead of time may be shipped with the game: `cache` in the assets directory (empty
// when there is none). It is read like the user's cache directory (see core/disk_cache.h).
std::string shippedCacheDirectory(const std::string& assetsDirectory);

}  // namespace wx
