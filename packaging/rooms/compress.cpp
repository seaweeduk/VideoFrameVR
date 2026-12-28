// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// Compresses the atlas of a room from pack.py, with all its smaller copies,
// into BC7 blocks, then packs the complete room. README.md has the command.

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

bool packRoom(std::vector<char>& room);

namespace {

// The kinds of BC7 block in use, in the format's own terms. A block has one
// or two groups of texels, each on a line between two ends. The two kinds
// left out have three groups and hardly ever win.
struct Mode {
  int number, groups, partitionBits, rotationBits, selectorBits;
  int colourBits, alphaBits;  // no alpha: the block is opaque
  enum Parity { kNone, kShared, kEach } parity;  // a last bit for all channels of an end
  int indexBits, secondBits;  // second: alpha has a line of its own
};
constexpr Mode kModes[] = {
    {1, 2, 6, 0, 0, 6, 0, Mode::kShared, 3, 0}, {3, 2, 6, 0, 0, 7, 0, Mode::kEach, 2, 0},
    {4, 1, 0, 2, 1, 5, 6, Mode::kNone, 2, 3},   {5, 1, 0, 2, 0, 7, 8, Mode::kNone, 2, 2},
    {6, 1, 0, 0, 0, 7, 7, Mode::kEach, 4, 0},   {7, 2, 6, 0, 0, 5, 5, Mode::kEach, 2, 0}};

constexpr int kWeights[5][16] = {
    {}, {}, {0, 21, 43, 64}, {0, 9, 18, 27, 37, 46, 55, 64},
    {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64}};

// The group of each texel, first texel lowest.
constexpr uint16_t kPairs[64] = {
    0xcccc, 0x8888, 0xeeee, 0xecc8, 0xc880, 0xfeec, 0xfec8, 0xec80,
    0xc800, 0xffec, 0xfe80, 0xe800, 0xffe8, 0xff00, 0xfff0, 0xf000,
    0xf710, 0x008e, 0x7100, 0x08ce, 0x008c, 0x7310, 0x3100, 0x8cce,
    0x088c, 0x3110, 0x6666, 0x366c, 0x17e8, 0x0ff0, 0x718e, 0x399c,
    0xaaaa, 0xf0f0, 0x5a5a, 0x33cc, 0x3c3c, 0x55aa, 0x9696, 0xa55a,
    0x73ce, 0x13c8, 0x324c, 0x3bdc, 0x6996, 0xc33c, 0x9966, 0x0660,
    0x0272, 0x04e4, 0x4e40, 0x2720, 0xc936, 0x936c, 0x39c6, 0x639c,
    0x9336, 0x9cc6, 0x817e, 0xe718, 0xccf0, 0x0fcc, 0x7744, 0xee22};
// The texel of the second group whose index has a bit less.
constexpr uint8_t kAnchor[64] = {
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
    15, 2,  8,  2,  2,  8,  8,  15, 2,  8,  2,  2,  8,  8,  2,  2,
    15, 15, 6,  8,  2,  8,  15, 15, 2,  8,  2,  2,  2,  15, 15, 6,
    6,  2,  6,  8,  15, 15, 2,  2,  15, 15, 15, 15, 15, 2,  2,  15};

struct Texels {
  int count = 0, channels = 0;
  int place[16];  // in the block
  int value[16][4];
};

// How the ends and the steps between them are stored.
struct Precision {
  int bits;  // of an end, parity included
  Mode::Parity parity;
  int indexBits;
};

struct Line {
  int error = INT_MAX;  // squared, summed over texels and channels
  int end[2][4]{};
  int index[16]{};  // the step of each texel, by its place
};

int widen(int code, int bits) { return code << (8 - bits) | code >> (2 * bits - 8); }

// Picks the nearest step for every texel. Gives up once it can't beat `limit`.
Line measure(const Texels& texels, const Precision& p, const int (&end)[2][4], int limit) {
  Line line;
  std::memcpy(line.end, end, sizeof(end));
  const int steps = 1 << p.indexBits;
  int colours[4][16];
  for (int c = 0; c < texels.channels; ++c) {
    const int a = widen(end[0][c], p.bits), b = widen(end[1][c], p.bits);
    for (int k = 0; k < steps; ++k) colours[c][k] = (a * 64 + (b - a) * kWeights[p.indexBits][k] + 32) >> 6;
  }
  int sum = 0;
  for (int i = 0; i < texels.count && sum < limit; ++i) {
    int error[16]{};
    for (int c = 0; c < texels.channels; ++c)
      for (int k = 0; k < 16; ++k) {
        const int off = colours[c][k & (steps - 1)] - texels.value[i][c];
        error[k] += off * off;
      }
    const int nearest = static_cast<int>(std::min_element(error, error + steps) - error);
    line.index[texels.place[i]] = nearest;
    sum += error[nearest];
  }
  if (sum < limit) line.error = sum;
  return line;
}

using Ends = float[2][4];

// The extent of the texels along the direction in which they vary most.
void principalEnds(const Texels& texels, Ends& ends) {
  float mean[4]{}, spread[4][4]{}, axis[4] = {1, 1.1f, 0.9f, 1.05f};
  for (int i = 0; i < texels.count; ++i)
    for (int c = 0; c < texels.channels; ++c) mean[c] += static_cast<float>(texels.value[i][c]) / texels.count;
  for (int i = 0; i < texels.count; ++i)
    for (int a = 0; a < texels.channels; ++a)
      for (int b = 0; b < texels.channels; ++b)
        spread[a][b] += (texels.value[i][a] - mean[a]) * (texels.value[i][b] - mean[b]);
  for (int round = 0; round < 12; ++round) {
    float next[4]{}, most = 0;
    for (int a = 0; a < texels.channels; ++a) {
      for (int b = 0; b < texels.channels; ++b) next[a] += spread[a][b] * axis[b];
      most = std::max(most, std::abs(next[a]));
    }
    if (most < 1e-6f) break;
    for (int a = 0; a < texels.channels; ++a) axis[a] = next[a] / most;
  }
  float square = 0, low = 0, high = 0;
  for (int c = 0; c < texels.channels; ++c) square += axis[c] * axis[c];
  for (int i = 0; i < texels.count; ++i) {
    float along = 0;
    for (int c = 0; c < texels.channels; ++c) along += (texels.value[i][c] - mean[c]) * axis[c] / square;
    low = std::min(low, along);
    high = std::max(high, along);
  }
  for (int c = 0; c < texels.channels; ++c) {
    ends[0][c] = mean[c] + low * axis[c];
    ends[1][c] = mean[c] + high * axis[c];
  }
}

// The ends that fit best if every texel keeps its step (least squares).
bool refit(const Texels& texels, const Line& line, int indexBits, Ends& ends) {
  float aa = 0, ab = 0, bb = 0, ax[4]{}, bx[4]{};
  for (int i = 0; i < texels.count; ++i) {
    const float b = kWeights[indexBits][line.index[texels.place[i]]] / 64.0f, a = 1 - b;
    aa += a * a;
    ab += a * b;
    bb += b * b;
    for (int c = 0; c < texels.channels; ++c) {
      ax[c] += a * texels.value[i][c];
      bx[c] += b * texels.value[i][c];
    }
  }
  const float det = aa * bb - ab * ab;
  if (det < 1e-4f) return false;
  for (int c = 0; c < texels.channels; ++c) {
    ends[0][c] = (ax[c] * bb - bx[c] * ab) / det;
    ends[1][c] = (bx[c] * aa - ax[c] * ab) / det;
  }
  return true;
}

Line fit(const Texels& texels, const Precision& p, bool thorough) {
  const int step = p.parity == Mode::kNone ? 1 : 2, top = (1 << p.bits) - step;
  Ends ends{};
  principalEnds(texels, ends);
  Line best;
  for (int round = 0; round < (thorough ? 8 : 2); ++round) {
    const int before = best.error;
    for (int parity = 0; parity < step * step; ++parity) {
      const int odd[2] = {parity & 1, parity >> 1};
      if (p.parity == Mode::kShared && odd[0] != odd[1]) continue;
      int end[2][4]{};
      for (int e = 0; e < 2; ++e)
        for (int c = 0; c < texels.channels; ++c) {
          const float code = ends[e][c] * ((1 << p.bits) - 1) / 255.0f;
          end[e][c] = std::clamp(step * static_cast<int>(std::lround((code - odd[e]) / step)), 0, top) + odd[e];
        }
      const Line line = measure(texels, p, end, best.error);
      if (line.error < best.error) best = line;
    }
    if (best.error == before || !best.error || !refit(texels, best, p.indexBits, ends)) break;
  }
  // Rounding the ends moved them off the best line. Try the neighbours.
  for (bool better = thorough; better && best.error;) {
    better = false;
    for (int e = 0; e < 2; ++e)
      for (int c = 0; c < texels.channels; ++c)
        for (const int by : {-step, step}) {
          int end[2][4];
          std::memcpy(end, best.end, sizeof(end));
          end[e][c] += by;
          if (end[e][c] < 0 || end[e][c] >= 1 << p.bits) continue;
          const Line line = measure(texels, p, end, best.error);
          if (line.error == INT_MAX) continue;
          best = line;
          better = true;
        }
  }
  return best;
}

struct Block {
  int error = INT_MAX;
  Mode mode{};
  int partition = 0, rotation = 0, selector = 0;
  Line lines[2], alpha;
};

int groupOf(const Block& block, int texel) {
  return block.mode.groups == 2 ? kPairs[block.partition] >> texel & 1 : 0;
}

// Fits the lines of one partition, rotation and selector.
Block encode(const uint8_t (&texels)[16][4], const Block& choice, bool thorough) {
  Block block = choice;
  const Mode& mode = block.mode;
  Texels groups[2], alone;
  const auto add = [](Texels& to, int channels, int place, const int* value) {
    to.channels = channels;
    to.place[to.count] = place;
    std::copy_n(value, channels, to.value[to.count++]);
  };
  for (int i = 0; i < 16; ++i) {
    int v[4] = {texels[i][0], texels[i][1], texels[i][2], texels[i][3]};
    if (block.rotation) std::swap(v[3], v[block.rotation - 1]);
    add(groups[groupOf(block, i)], mode.alphaBits && !mode.secondBits ? 4 : 3, i, v);
    add(alone, 1, i, &v[3]);
  }
  const int first = block.selector ? mode.secondBits : mode.indexBits;
  const Precision precision{mode.colourBits + (mode.parity != Mode::kNone), mode.parity, first};
  block.error = 0;
  for (int g = 0; g < mode.groups; ++g) {
    block.lines[g] = fit(groups[g], precision, thorough);
    block.error += block.lines[g].error;
  }
  if (mode.secondBits) {
    block.alpha = fit(alone, {mode.alphaBits, Mode::kNone, mode.indexBits + mode.secondBits - first}, thorough);
    block.error += block.alpha.error;
  }
  return block;
}

struct Bits {
  uint8_t* out;
  int at = 0;
  void put(int value, int count) {
    for (int i = 0; i < count; ++i, ++at) out[at >> 3] |= (value >> i & 1) << (at & 7);
  }
};

void write(Block block, uint8_t* out) {
  const Mode& mode = block.mode;
  std::memset(out, 0, 16);
  Bits bits{out};
  bits.put(1 << mode.number, mode.number + 1);
  bits.put(block.partition, mode.partitionBits);
  bits.put(block.rotation, mode.rotationBits);
  bits.put(block.selector, mode.selectorBits);

  // An index at an anchor must be in the lower half. Swap the ends if not.
  const int first = block.selector ? mode.secondBits : mode.indexBits;
  const int second = mode.indexBits + mode.secondBits - first;
  const int anchors[2] = {0, kAnchor[block.partition]};
  const auto turn = [](Line& line, int anchor, int indexBits) {
    if (line.index[anchor] < 1 << (indexBits - 1)) return;
    std::swap(line.end[0], line.end[1]);
    for (int& i : line.index) i = (1 << indexBits) - 1 - i;
  };
  for (int g = 0; g < mode.groups; ++g) turn(block.lines[g], anchors[g], first);
  if (second) turn(block.alpha, 0, second);

  const int parity = mode.parity != Mode::kNone;
  for (int c = 0; c < 3; ++c)
    for (int g = 0; g < mode.groups; ++g)
      for (const auto& end : block.lines[g].end) bits.put(end[c] >> parity, mode.colourBits);
  if (mode.alphaBits)
    for (int g = 0; g < mode.groups; ++g)
      for (int e = 0; e < 2; ++e)
        bits.put(mode.secondBits ? block.alpha.end[e][0] : block.lines[g].end[e][3] >> parity, mode.alphaBits);
  for (int g = 0; g < mode.groups && parity; ++g)
    for (int e = 0; e < (mode.parity == Mode::kShared ? 1 : 2); ++e) bits.put(block.lines[g].end[e][0] & 1, 1);

  const auto putFirst = [&] {
    for (int i = 0; i < 16; ++i) {
      const int g = groupOf(block, i);
      bits.put(block.lines[g].index[i], first - (i == anchors[g]));
    }
  };
  const auto putSecond = [&] {
    for (int i = 0; i < 16 && second; ++i) bits.put(block.alpha.index[i], second - !i);
  };
  // The shorter indices go first.
  if (block.selector) putSecond();
  putFirst();
  if (!block.selector) putSecond();
}

// Tries everything roughly, then the most promising of each mode properly.
Block best(const uint8_t (&texels)[16][4]) {
  const bool opaque = std::all_of(std::begin(texels), std::end(texels), [](const auto& t) { return t[3] == 255; });
  Block found;
  for (const Mode& mode : kModes) {
    if (!found.error || (!mode.alphaBits && !opaque)) continue;
    std::vector<Block> tries;
    for (int partition = 0; partition < 1 << mode.partitionBits; ++partition)
      for (int rotation = 0; rotation < 1 << mode.rotationBits; ++rotation)
        for (int selector = 0; selector < 1 << mode.selectorBits; ++selector)
          tries.push_back(encode(texels, {0, mode, partition, rotation, selector, {}, {}}, false));
    std::stable_sort(tries.begin(), tries.end(), [](const Block& a, const Block& b) { return a.error < b.error; });
    for (size_t i = 0; i < std::min<size_t>(tries.size(), 3); ++i) {
      const Block block = encode(texels, tries[i], true);
      if (block.error < found.error) found = block;
    }
  }
  return found;
}

struct Image {
  int width, height;
  std::vector<uint8_t> texels;
  const uint8_t* at(int x, int y) const {
    return &texels[4 * (size_t(std::min(y, height - 1)) * width + std::min(x, width - 1))];
  }
};

// The average of each 2x2, colours in linear light.
Image half(const Image& from) {
  static const std::vector<float> linear = [] {
    std::vector<float> table;
    for (int i = 0; i < 256; ++i) {
      const float s = i / 255.0f;
      table.push_back(s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f));
    }
    return table;
  }();
  Image to{std::max(1, from.width / 2), std::max(1, from.height / 2), {}};
  for (int y = 0; y < to.height; ++y)
    for (int x = 0; x < to.width; ++x)
      for (int c = 0; c < 4; ++c) {
        float sum = 0;
        for (int i = 0; i < 4; ++i) {
          const uint8_t v = from.at(2 * x + (i & 1), 2 * y + (i >> 1))[c];
          sum += (c < 3 ? linear[v] : v / 255.0f) / 4;
        }
        if (c < 3) sum = sum <= 0.0031308f ? 12.92f * sum : 1.055f * std::pow(sum, 1 / 2.4f) - 0.055f;
        to.texels.push_back(static_cast<uint8_t>(std::lround(255 * sum)));
      }
  return to;
}

}  // namespace

static void encodeAtlas(std::vector<char>& room, const uint32_t size[2]) {
  const size_t pixels = size_t(size[0]) * size[1] * 4;
  Image image{int(size[0]), int(size[1]), {room.end() - pixels, room.end()}};
  room.resize(room.size() - pixels);
  std::memcpy(room.data(), "VRR5", 4);
  while (true) {
    const int columns = (image.width + 3) / 4, rows = (image.height + 3) / 4;
    const size_t start = room.size();
    room.resize(start + size_t(columns) * rows * 16);
    double error = 0;
#pragma omp parallel for schedule(dynamic) reduction(+ : error)
    for (int y = 0; y < rows; ++y)
      for (int x = 0; x < columns; ++x) {
        uint8_t texels[16][4];
        for (int i = 0; i < 16; ++i) std::memcpy(texels[i], image.at(4 * x + i % 4, 4 * y + i / 4), 4);
        const Block block = best(texels);
        write(block, reinterpret_cast<uint8_t*>(&room[start + 16 * (size_t(y) * columns + x)]));
        error += block.error;
      }
    std::printf("%dx%d: %.2f levels off (RMS)\n", image.width, image.height, std::sqrt(error / (64.0 * columns * rows)));
    std::fflush(stdout);
    if (image.width == 1 && image.height == 1) break;
    image = half(image);
  }
}

int main(int argc, char** argv) {
  const bool check = argc == 4 && !std::strcmp(argv[1], "--check");
  if (!check && argc != 3) {
    std::fprintf(stderr, "Usage: compress-room [--check] FROM.room TO.room\n");
    return 2;
  }
  const char* from = argv[argc - 2];
  const char* to = argv[argc - 1];
  std::ifstream in(from, std::ios::binary);
  std::vector<char> room((std::istreambuf_iterator<char>(in)), {});
  const size_t raw = room.size();
  if (raw >= 24 && !std::memcmp(room.data(), "VRR4", 4)) {
    uint32_t size[2];
    std::memcpy(size, &room[16], sizeof(size));
    if (!size[0] || !size[1] || size[0] > 4096 || size[1] > 4096 ||
        raw < 24 + size[0] * size[1] * 4) {
      std::fprintf(stderr, "Invalid atlas in %s\n", from);
      return 1;
    }
    encodeAtlas(room, size);
  }
  const size_t bc7 = room.size();
  if (!packRoom(room)) {
    std::fprintf(stderr, "Can't pack and verify %s. Expected a VRR4 or VRR5 room.\n", from);
    return 1;
  }
  std::printf("%s: %zu bytes raw, %zu with BC7, %zu packed\n", to, raw, bc7, room.size());
  if (check) {
    std::ifstream packed(to, std::ios::binary);
    if (!std::equal(room.begin(), room.end(), std::istreambuf_iterator<char>(packed), {})) {
      std::fprintf(stderr, "%s doesn't match. Repack it from %s.\n", to, from);
      return 1;
    }
    return 0;
  }
  std::ofstream out(to, std::ios::binary);
  if (!out.write(room.data(), std::streamsize(room.size())).flush()) {
    std::fprintf(stderr, "Can't write %s\n", to);
    return 1;
  }
}
