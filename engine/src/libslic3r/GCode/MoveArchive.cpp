#include "MoveArchive.hpp"

#include "libslic3r/Exception.hpp"

#include <boost/nowide/cstdio.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <type_traits>

#ifdef PANCAKE_X86_ASM
#include "libslic3r/asm/Dispatch.hpp"

#include <immintrin.h>
#endif

namespace Slic3r {

void LineMap::push_back(unsigned int line, size_t count)
{
    if (m_runs.empty() || m_runs.back().line + (unsigned int) (m_size - m_runs.back().first) != line)
        m_runs.push_back({ m_size, line });
    m_size += count;
}

void LineMap::back(unsigned int line)
{
    if (m_runs.back().first == --m_size)
        m_runs.pop_back();
    push_back(line);
}

void LineMap::shift_tail(size_t count)
{
    if (count == 0)
        return;
    const size_t first = m_size - count;
    size_t       run   = find(first, 0);
    if (m_runs[run].first != first) {
        m_runs.insert(m_runs.begin() + run + 1, { first, m_runs[run].line + (unsigned int) (first - m_runs[run].first) });
        ++run;
    }
    for (; run < m_runs.size(); ++run)
        ++m_runs[run].line;
}

size_t LineMap::find(size_t index, size_t hint) const
{
    if (hint < m_runs.size() && m_runs[hint].first <= index) {
        for (size_t run = hint; run < std::min(hint + 4, m_runs.size()); ++run)
            if (run + 1 == m_runs.size() || m_runs[run + 1].first > index)
                return run;
    }
    return size_t(std::upper_bound(m_runs.begin(), m_runs.end(), index, [](size_t value, const Run &run) { return value < run.first; }) - m_runs.begin()) - 1;
}

unsigned int LineMap::remap(unsigned int line, size_t &hint) const
{
    if (line == 0 || line > m_size)
        return line;
    hint = find(line - 1, hint);
    return m_runs[hint].line + (unsigned int) (line - 1 - m_runs[hint].first);
}

#ifdef _MSC_VER
#define SLIC3R_NOINLINE __declspec(noinline)
#else
#define SLIC3R_NOINLINE __attribute__((noinline))
#endif

namespace {

using Move = MoveArchive::Move;

struct Word
{
    enum Index { Line, Kind, X, Y, Z, DeltaE, Feedrate, ActualFeedrate, Width, Height, Mm3, Time, StealthTime, LayerId, State, Flags, Count };
};
using Words = std::array<uint32_t, Word::Count>;
static_assert(sizeof(Move) == sizeof(Words), "MoveArchive stores every word of a MoveVertex.");
static_assert(offsetof(Move, extrusion_role) == offsetof(Move, type) + 1 && offsetof(Move, cp_color_id) == offsetof(Move, type) + 3);
static_assert(offsetof(Move, clearance_from_unknown) == offsetof(Move, internal_only) + 3);

inline Words to_words(const Move &move)
{
    Words words;
    std::memcpy(words.data(), static_cast<const void *>(&move), sizeof(words));
    return words;
}

inline Move to_move(const Words &words)
{
    Move move;
    std::memcpy(static_cast<void *>(&move), words.data(), sizeof(words));
    return move;
}

class ByteWriter
{
public:
    explicit ByteWriter(uint8_t *at) : m_at(at) {}
    template<class T> void put(const T &value)
    {
        std::memcpy(m_at, &value, sizeof(T));
        m_at += sizeof(T);
    }
    uint8_t *&at() { return m_at; }

private:
    uint8_t *m_at;
};

class ByteReader
{
public:
    explicit ByteReader(const uint8_t *at) : m_at(at) {}
    template<class T> T get()
    {
        T value;
        std::memcpy(&value, m_at, sizeof(T));
        m_at += sizeof(T);
        return value;
    }
    const uint8_t *&at() { return m_at; }

private:
    const uint8_t *m_at;
};

constexpr double PositionSteps = 1000., ExtrusionSteps = 1e5;

inline int64_t steps_of(double value, double steps)
{
    const double scaled = value * steps;
    return std::abs(scaled) < 1e12 ? int64_t(std::llrint(scaled)) : 0;
}

struct Steps
{
    int64_t x{ 0 }, y{ 0 };

    static Steps of(const Move &move, const Vec3d &offset)
    {
        return { steps_of(double(move.position.x()) - offset.x(), PositionSteps), steps_of(double(move.position.y()) - offset.y(), PositionSteps) };
    }
    void place(Move &move, const Vec3d &offset) const
    {
        move.position.x() = float(double(x) / PositionSteps + offset.x());
        move.position.y() = float(double(y) / PositionSteps + offset.y());
    }
};

inline bool fits_short(int64_t value) { return value >= INT16_MIN && value <= INT16_MAX; }

enum Bit { LineBit, KindBit, RawXYBit, ZBit, RawDeltaEBit, FeedrateBit, ActualFeedrateBit, WidthBit, HeightBit, Mm3Bit, OtherBit, StateBit, FlagsBit, ManyBit };
constexpr int    BetweenShift = ManyBit + 1;
constexpr size_t MaxMoveBytes = 2 * sizeof(uint16_t) + sizeof(Move), PackedSlack = 64;

struct BetweenBits
{
    enum { NewSpeed = 1, NewState = 2, Raw = 4 };
};

SLIC3R_NOINLINE void interpolate(const Move &from, const Move &to, float t, Move &move)
{
    move.position = from.position + t * (to.position - from.position);
    if (from.type != to.type)
        return;
    move.delta_extruder = lerp(from.delta_extruder, to.delta_extruder, t);
    if (to.type != EMoveType::Wipe) {
        move.width  = lerp(from.width, to.width, t);
        move.height = lerp(from.height, to.height, t);
    }
}

inline void between(const Move &from, const Move &to, float t, Move &move)
{
    move               = to;
    move.time          = { 0.f, 0.f };
    move.internal_only = true;
    move.timing_only   = true;
    interpolate(from, to, t, move);
}

#ifdef PANCAKE_X86_ASM
const bool use_avx512 = avx512_enabled("PANCAKE_DISABLE_MOVES_ASM");
#endif

class BlockCoder
{
public:
    explicit BlockCoder(const std::vector<Vec3d> &offsets) : m_offsets(offsets) {}

    uint8_t *pack(const Move *moves, size_t count, uint8_t *bytes)
    {
#ifdef PANCAKE_X86_ASM
        if (use_avx512)
            return this->pack_wide(moves, count, bytes);
#endif
        ByteWriter out(bytes);
        for (size_t i = 0; i < count;) {
            size_t real = i;
            while (real < count && moves[real].timing_only)
                ++real;
            if (real == count) {
                out.put(uint16_t(0xffff));
                for (; i < count; ++i)
                    out.put(without_time(moves[i]));
                break;
            }
            this->pack_real(moves[real], real - i, out);
            float speed = moves[real].actual_feedrate;
            for (; i < real; ++i)
                this->pack_between(moves[i], moves[real], speed, out);
            m_last = moves[real];
            ++i;
        }
        return out.at();
    }

    void unpack(const uint8_t *bytes, size_t count, Move *moves)
    {
#ifdef PANCAKE_X86_ASM
        if (use_avx512) {
            this->unpack_wide(bytes, count, moves);
            return;
        }
#endif
        ByteReader in(bytes);
        for (size_t i = 0; i < count;) {
            const auto mask = in.get<uint16_t>();
            if (mask == 0xffff) {
                for (; i < count; ++i)
                    moves[i] = to_move(in.get<Words>());
                break;
            }
            const size_t extra = mask >> ManyBit & 1 ? in.get<uint16_t>() : mask >> BetweenShift;
            Move        &real  = moves[i + extra];
            this->unpack_real(mask, in, real);
            float speed = real.actual_feedrate;
            for (size_t end = i + extra; i < end; ++i)
                this->unpack_between(real, speed, in, moves[i]);
            m_last = moves[i++];
        }
    }

private:
#ifdef PANCAKE_X86_ASM
    uint8_t *pack_wide(const Move *moves, size_t count, uint8_t *bytes);
    void     unpack_wide(const uint8_t *bytes, size_t count, Move *moves);
#endif

    static const Vec3d &no_offset()
    {
        static const Vec3d none = Vec3d::Zero();
        return none;
    }
    const Vec3d &offset(const Move &move) const { return move.extruder_id < m_offsets.size() ? m_offsets[move.extruder_id] : no_offset(); }

    void pack_real(const Move &move, size_t extra, ByteWriter &out)
    {
        const Words words = to_words(move), last = to_words(m_last);
        uint32_t    mask  = 0;
        const auto  differs = [&](Bit bit, bool different) {
            mask |= uint32_t(different) << bit;
            return different;
        };
        const Steps steps = Steps::of(move, this->offset(move));
        Move        placed = move;
        steps.place(placed, this->offset(move));
        const Words   placed_words = to_words(placed);
        const int64_t dx = steps.x - m_steps.x, dy = steps.y - m_steps.y;
        const bool    raw_xy = placed_words[Word::X] != words[Word::X] || placed_words[Word::Y] != words[Word::Y] || !fits_short(dx) || !fits_short(dy);
        const int64_t e      = steps_of(move.delta_extruder, ExtrusionSteps);
        Move          extruded = move;
        extruded.delta_extruder = float(double(e) / ExtrusionSteps);
        const bool raw_e = !fits_short(e) || to_words(extruded)[Word::DeltaE] != words[Word::DeltaE];
        differs(LineBit, words[Word::Line] != last[Word::Line] + 1);
        differs(KindBit, words[Word::Kind] != last[Word::Kind]);
        differs(RawXYBit, raw_xy);
        differs(ZBit, words[Word::Z] != last[Word::Z]);
        differs(RawDeltaEBit, raw_e);
        differs(FeedrateBit, words[Word::Feedrate] != last[Word::Feedrate]);
        differs(ActualFeedrateBit, words[Word::ActualFeedrate] != last[Word::ActualFeedrate]);
        differs(WidthBit, words[Word::Width] != last[Word::Width]);
        differs(HeightBit, words[Word::Height] != last[Word::Height]);
        differs(Mm3Bit, words[Word::Mm3] != last[Word::Mm3]);
        differs(OtherBit, words[Word::StealthTime] != 0 || words[Word::LayerId] != last[Word::LayerId]);
        differs(StateBit, words[Word::State] != last[Word::State]);
        differs(FlagsBit, words[Word::Flags] != last[Word::Flags]);
        const bool many = extra > 2;
        out.put(uint16_t(mask | uint32_t(many) << ManyBit | uint32_t(many ? 0 : extra) << BetweenShift));
        if (many)
            out.put(uint16_t(extra));
        const auto put = [&](Bit bit, Word::Index word) {
            if (mask >> bit & 1)
                out.put(words[word]);
        };
        put(LineBit, Word::Line);
        put(KindBit, Word::Kind);
        if (raw_xy) {
            out.put(words[Word::X]);
            out.put(words[Word::Y]);
        } else {
            out.put(int16_t(dx));
            out.put(int16_t(dy));
        }
        put(ZBit, Word::Z);
        if (raw_e)
            out.put(words[Word::DeltaE]);
        else
            out.put(int16_t(e));
        put(FeedrateBit, Word::Feedrate);
        put(ActualFeedrateBit, Word::ActualFeedrate);
        put(WidthBit, Word::Width);
        put(HeightBit, Word::Height);
        put(Mm3Bit, Word::Mm3);
        out.put(words[Word::Time]);
        put(OtherBit, Word::StealthTime);
        put(OtherBit, Word::LayerId);
        put(StateBit, Word::State);
        put(FlagsBit, Word::Flags);
        m_steps = steps;
    }

    void unpack_real(uint16_t mask, ByteReader &in, Move &move)
    {
        const auto get = [mask, &in](Bit bit, auto &value) {
            static_assert(sizeof(value) == sizeof(uint32_t));
            if (mask >> bit & 1)
                value = in.get<std::decay_t<decltype(value)>>();
        };
        move = m_last;
        ++move.gcode_id;
        get(LineBit, move.gcode_id);
        if (mask >> KindBit & 1) {
            const auto kind = in.get<std::array<uint8_t, 4>>();
            std::memcpy(static_cast<void *>(&move.type), kind.data(), kind.size());
        }
        const Vec3d &origin = this->offset(move);
        const bool   raw_xy = mask >> RawXYBit & 1;
        if (raw_xy) {
            move.position.x() = in.get<float>();
            move.position.y() = in.get<float>();
            m_steps           = Steps::of(move, origin);
        } else {
            m_steps.x += in.get<int16_t>();
            m_steps.y += in.get<int16_t>();
            m_steps.place(move, origin);
        }
        get(ZBit, move.position.z());
        move.delta_extruder = mask >> RawDeltaEBit & 1 ? in.get<float>() : float(double(in.get<int16_t>()) / ExtrusionSteps);
        get(FeedrateBit, move.feedrate);
        get(ActualFeedrateBit, move.actual_feedrate);
        get(WidthBit, move.width);
        get(HeightBit, move.height);
        get(Mm3Bit, move.mm3_per_mm);
        move.time = { in.get<float>(), 0.f };
        get(OtherBit, move.time[1]);
        get(OtherBit, move.layer_id);
        get(StateBit, move.state);
        if (mask >> FlagsBit & 1) {
            const auto flags = in.get<std::array<uint8_t, 4>>();
            std::memcpy(static_cast<void *>(&move.internal_only), flags.data(), flags.size());
        }
    }

    void pack_between(const Move &move, const Move &real, float &speed, ByteWriter &out) const
    {
        const float t            = move.time[0];
        Move        expected;
        between(m_last, real, t, expected);
        expected.actual_feedrate = move.actual_feedrate;
        expected.state           = move.state;
        const Words words        = without_time(move);
        if (words != to_words(expected)) {
            out.put(uint8_t(BetweenBits::Raw));
            out.put(words);
            return;
        }
        const bool new_speed = words[Word::ActualFeedrate] != float_bits(speed), new_state = move.state != real.state;
        out.put(uint8_t((new_speed ? BetweenBits::NewSpeed : 0) | (new_state ? BetweenBits::NewState : 0)));
        out.put(t);
        if (new_speed)
            out.put(move.actual_feedrate);
        if (new_state)
            out.put(uint32_t(move.state));
        speed = move.actual_feedrate;
    }

    void unpack_between(const Move &real, float &speed, ByteReader &in, Move &move) const
    {
        const auto bits = in.get<uint8_t>();
        if (bits & BetweenBits::Raw) {
            move = to_move(in.get<Words>());
            return;
        }
        between(m_last, real, in.get<float>(), move);
        if (bits & BetweenBits::NewSpeed)
            speed = in.get<float>();
        if (bits & BetweenBits::NewState)
            move.state = in.get<uint32_t>();
        move.actual_feedrate = speed;
    }

    static Words without_time(Move move)
    {
        move.time[0] = 0.f;
        return to_words(move);
    }

    static uint32_t float_bits(float value)
    {
        uint32_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
    }

    const std::vector<Vec3d> &m_offsets;
    Move                      m_last;
    Steps                     m_steps;
};

#ifdef PANCAKE_X86_ASM
#define SLIC3R_AVX512 __attribute__((target("avx512f,avx512vl,avx512bw,avx512dq,bmi2,popcnt")))

struct WideMoves
{
    static constexpr int HeadLanes = 4, TailLanes = 10, TailStart = Word::Feedrate;

    static uint32_t head_lanes(uint32_t mask) { return (mask & (1u << LineBit | 1u << KindBit | 1u << ZBit)) | 1u << 2; }
    static uint32_t tail_lanes(uint32_t mask)
    {
        return (mask >> FeedrateBit & 0x1f) | 1u << (Word::Time - TailStart) | (mask >> OtherBit & 1) * 0xc0 | (mask >> (StateBit - (Word::State - TailStart)) & 0x300);
    }
    static_assert(LineBit == 0 && KindBit == 1 && ZBit == 3 && RawXYBit == 2);
    static_assert(Mm3Bit - FeedrateBit == 4 && FlagsBit == StateBit + 1 && Word::StealthTime - TailStart == 6 && Word::State - TailStart == 8);
};

SLIC3R_AVX512 inline __m512i between_wide(__m512i from, __m512i to, float t)
{
    constexpr __mmask16 placed = 1 << Word::X | 1 << Word::Y | 1 << Word::Z, sized = 1 << Word::Width | 1 << Word::Height, extruded = 1 << Word::DeltaE;
    constexpr uint32_t  extrusion_type = 0xff;
    const __m128i kinds   = _mm_unpacklo_epi32(_mm512_castsi512_si128(_mm512_maskz_compress_epi32(1 << Word::Kind, from)),
                                               _mm512_castsi512_si128(_mm512_maskz_compress_epi32(1 << Word::Kind, to)));
    const uint32_t from_type = uint32_t(_mm_cvtsi128_si32(kinds)) & extrusion_type, to_type = uint32_t(_mm_extract_epi32(kinds, 1)) & extrusion_type;
    const __mmask16 scaled = from_type != to_type ? 0 : to_type == uint32_t(EMoveType::Wipe) ? extruded : extruded | sized;
    const __m512  part  = _mm512_set1_ps(t), rest = _mm512_set1_ps(1.f - t);
    const __m512  begin = _mm512_castsi512_ps(_mm512_maskz_mov_epi32(placed | sized | extruded, from));
    const __m512  end   = _mm512_castsi512_ps(_mm512_maskz_mov_epi32(placed | sized | extruded, to));
    const __m512i moved = _mm512_castps_si512(_mm512_add_ps(begin, _mm512_mul_ps(part, _mm512_sub_ps(end, begin))));
    const __m512i mixed = _mm512_castps_si512(_mm512_add_ps(_mm512_mul_ps(rest, begin), _mm512_mul_ps(part, end)));
    __m512i       words = _mm512_mask_mov_epi32(_mm512_mask_mov_epi32(to, placed, moved), scaled, mixed);
    words = _mm512_maskz_mov_epi32(__mmask16(~(1 << Word::Time | 1 << Word::StealthTime)), words);
    return _mm512_mask_mov_epi8(words, __mmask64(3) << (Word::Flags * 4), _mm512_set1_epi8(1));
}
static_assert(offsetof(Move, type) == Word::Kind * 4 && offsetof(Move, internal_only) == Word::Flags * 4 && offsetof(Move, timing_only) == Word::Flags * 4 + 1);

SLIC3R_AVX512 void BlockCoder::unpack_wide(const uint8_t *bytes, size_t count, Move *moves)
{
    const __m512i one_line = _mm512_maskz_set1_epi32(1 << Word::Line, 1);
    const __m256d units    = _mm256_setr_pd(PositionSteps, PositionSteps, ExtrusionSteps, 1.);
    const __m512i heads    = _mm512_setr_epi32(Word::Line, Word::Kind, Word::X, Word::Z, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    const __m512i merge    = _mm512_setr_epi32(0, 1, 16, 17, 3, 18, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    __m512i       last     = _mm512_loadu_si512(&m_last);
    __m128i       steps    = _mm_loadu_si128(reinterpret_cast<const __m128i *>(&m_steps));
    __m256d       origin   = _mm256_setzero_pd();
    int           extruder = -1;
    const Move    first    = m_last;
    const Move   *before   = &first;
    ByteReader    in(bytes);
    for (size_t i = 0; i < count;) {
        const auto mask = in.get<uint16_t>();
        if (mask == 0xffff) {
            for (; i < count; ++i)
                moves[i] = to_move(in.get<Words>());
            break;
        }
        const size_t extra = mask >> ManyBit & 1 ? in.get<uint16_t>() : mask >> BetweenShift;
        Move        &real  = moves[i + extra];
        if (mask & (1u << RawXYBit | 1u << RawDeltaEBit)) {
            _mm_storeu_si128(reinterpret_cast<__m128i *>(&m_steps), steps);
            m_last = *before;
            this->unpack_real(mask, in, real);
            last  = _mm512_loadu_si512(&real);
            steps = _mm_loadu_si128(reinterpret_cast<const __m128i *>(&m_steps));
        } else {
            const uint32_t head = WideMoves::head_lanes(mask), tail = WideMoves::tail_lanes(mask);
            const int      head_size = _mm_popcnt_u32(head), tail_size = _mm_popcnt_u32(tail);
            const __m128i  head_words = _mm_mask_expand_epi32(_mm512_castsi512_si128(_mm512_permutexvar_epi32(heads, _mm512_add_epi32(last, one_line))), __mmask8(head),
                                                              _mm_maskz_loadu_epi32(__mmask8((1u << head_size) - 1), in.at()));
            in.at() += head_size * sizeof(uint32_t);
            const int16_t extruded = in.get<int16_t>();
            const __m512i tail_words = _mm512_mask_expand_epi32(_mm512_maskz_mov_epi32(0x3bf, _mm512_alignr_epi32(last, last, WideMoves::TailStart)), __mmask16(tail),
                                                                _mm512_maskz_loadu_epi32(__mmask16((1u << tail_size) - 1), in.at()));
            in.at() += tail_size * sizeof(uint32_t);
            const int id = _mm_extract_epi8(head_words, 6);
            if (id != extruder) {
                extruder = id;
                const Vec3d &offset = size_t(id) < m_offsets.size() ? m_offsets[id] : no_offset();
                origin = _mm256_setr_pd(offset.x(), offset.y(), 0., 0.);
            }
            steps = _mm_add_epi64(steps, _mm_cvtepi16_epi64(_mm_shuffle_epi32(head_words, 2)));
            const __m256d scaled = _mm256_insertf128_pd(_mm256_castpd128_pd256(_mm_cvtepi64_pd(steps)), _mm_cvtsi32_sd(_mm_setzero_pd(), extruded), 1);
            const __m128i placed = _mm_castps_si128(_mm256_cvtpd_ps(_mm256_add_pd(_mm256_div_pd(scaled, units), origin)));
            last = _mm512_mask_alignr_epi32(_mm512_permutex2var_epi32(_mm512_castsi128_si512(head_words), merge, _mm512_castsi128_si512(placed)), 0xffc0,
                                            tail_words, tail_words, 16 - WideMoves::TailStart);
            _mm512_storeu_si512(&real, last);
        }
        if (extra > 0) {
            const __m512i from  = _mm512_loadu_si512(before);
            __m128i       speed = _mm_castps_si128(_mm_load_ss(&real.actual_feedrate));
            for (size_t end = i + extra; i < end; ++i) {
                const auto bits = in.get<uint8_t>();
                if (bits & BetweenBits::Raw) {
                    moves[i] = to_move(in.get<Words>());
                    continue;
                }
                __m512i words = between_wide(from, last, in.get<float>());
                if (bits & BetweenBits::NewSpeed)
                    speed = _mm_cvtsi32_si128(in.get<int32_t>());
                if (bits & BetweenBits::NewState)
                    words = _mm512_mask_set1_epi32(words, 1 << Word::State, in.get<int32_t>());
                _mm512_storeu_si512(&moves[i], _mm512_mask_broadcastd_epi32(words, 1 << Word::ActualFeedrate, speed));
            }
        }
        before = &moves[i++];
    }
}

SLIC3R_AVX512 uint8_t *BlockCoder::pack_wide(const Move *moves, size_t count, uint8_t *bytes)
{
    const __m512i one_line = _mm512_maskz_set1_epi32(1 << Word::Line, 1);
    const __m256d units    = _mm256_setr_pd(PositionSteps, PositionSteps, ExtrusionSteps, 1.);
    const __m256d far      = _mm256_set1_pd(1e12);
    const __m128i corner   = _mm_setr_epi32(Word::X, Word::Y, Word::DeltaE, Word::DeltaE);
    __m512i       last     = _mm512_loadu_si512(&m_last);
    __m128i       steps    = _mm_loadu_si128(reinterpret_cast<const __m128i *>(&m_steps));
    __m256d       origin   = _mm256_setzero_pd();
    int           extruder = -1;
    const Move    first    = m_last;
    const Move   *before   = &first;
    ByteWriter    out(bytes);
    for (size_t i = 0; i < count;) {
        size_t real = i;
        while (real < count && moves[real].timing_only)
            ++real;
        if (real == count) {
            out.put(uint16_t(0xffff));
            for (; i < count; ++i)
                out.put(without_time(moves[i]));
            break;
        }
        const size_t  extra = real - i;
        const __m512i words = _mm512_loadu_si512(&moves[real]);
        if (const int id = moves[real].extruder_id; id != extruder) {
            extruder = id;
            const Vec3d &offset = this->offset(moves[real]);
            origin = _mm256_setr_pd(offset.x(), offset.y(), 0., 0.);
        }
        const __m128i placed  = _mm512_castsi512_si128(_mm512_permutexvar_epi32(_mm512_castsi128_si512(corner), words));
        const __m256d scaled  = _mm256_mul_pd(_mm256_sub_pd(_mm256_cvtps_pd(_mm_castsi128_ps(placed)), origin), units);
        const __mmask8 near   = _mm256_cmp_pd_mask(_mm256_andnot_pd(_mm256_set1_pd(-0.), scaled), far, _CMP_LT_OQ);
        const __m256i rounded = _mm256_maskz_cvtpd_epi64(near, scaled);
        const __m128i again   = _mm_castps_si128(_mm256_cvtpd_ps(_mm256_add_pd(_mm256_div_pd(_mm256_cvtepi64_pd(rounded), units), origin)));
        const __m256i change  = _mm256_sub_epi64(rounded, _mm256_zextsi128_si256(steps));
        const __m128i shorts  = _mm256_cvtepi64_epi16(change);
        const uint32_t raw    = uint32_t(_mm_cmpneq_epi32_mask(again, placed)) | uint32_t(_mm256_cmpneq_epi64_mask(_mm256_cvtepi16_epi64(shorts), change));
        const uint32_t differs = _mm512_cmpneq_epi32_mask(words, _mm512_maskz_mov_epi32(0xefff, _mm512_add_epi32(last, one_line)));
        if (raw & 7) {
            _mm_storeu_si128(reinterpret_cast<__m128i *>(&m_steps), steps);
            m_last = *before;
            this->pack_real(moves[real], extra, out);
            steps = _mm_loadu_si128(reinterpret_cast<const __m128i *>(&m_steps));
        } else {
            const uint32_t mask = (differs & 1) << LineBit | (differs >> Word::Kind & 1) << KindBit | (differs >> Word::Z & 1) << ZBit |
                                  (differs >> Word::Feedrate & 0x1f) << FeedrateBit | uint32_t((differs >> Word::StealthTime & 3) != 0) << OtherBit |
                                  (differs >> Word::State & 3) << StateBit;
            const bool many = extra > 2;
            out.put(uint16_t(mask | uint32_t(many) << ManyBit | uint32_t(many ? 0 : extra) << BetweenShift));
            if (many)
                out.put(uint16_t(extra));
            const uint32_t head = WideMoves::head_lanes(mask), tail = WideMoves::tail_lanes(mask);
            const __m128i  head_words = _mm_unpacklo_epi64(_mm512_castsi512_si128(words),
                                                           _mm_unpacklo_epi32(shorts, _mm512_extracti32x4_epi32(words, 1)));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(out.at()), _mm_maskz_compress_epi32(__mmask8(head), head_words));
            out.at() += _mm_popcnt_u32(head) * sizeof(uint32_t);
            out.put(int16_t(_mm_extract_epi16(shorts, 2)));
            _mm512_storeu_si512(out.at(), _mm512_maskz_compress_epi32(__mmask16(tail), _mm512_alignr_epi32(words, words, WideMoves::TailStart)));
            out.at() += _mm_popcnt_u32(tail) * sizeof(uint32_t);
            steps = _mm256_castsi256_si128(rounded);
        }
        for (uint32_t speed = float_bits(moves[real].actual_feedrate); i < real; ++i) {
            const Move   &move  = moves[i];
            const __m512i own   = _mm512_loadu_si512(&move);
            constexpr __mmask16 compared = __mmask16(~(1 << Word::ActualFeedrate | 1 << Word::State | 1 << Word::Time));
            if (_mm512_mask_cmpneq_epi32_mask(compared, own, between_wide(last, words, move.time[0])) != 0) {
                out.put(uint8_t(BetweenBits::Raw));
                out.put(without_time(move));
                continue;
            }
            const uint32_t own_speed = float_bits(move.actual_feedrate);
            const bool     new_speed = own_speed != speed, new_state = move.state != moves[real].state;
            out.put(uint8_t((new_speed ? BetweenBits::NewSpeed : 0) | (new_state ? BetweenBits::NewState : 0)));
            out.put(move.time[0]);
            if (new_speed)
                out.put(own_speed);
            if (new_state)
                out.put(uint32_t(move.state));
            speed = own_speed;
        }
        last   = words;
        before = &moves[real];
        ++i;
    }
    return out.at();
}
#endif

inline bool same_bits(const JointPose &a, const JointPose &b)
{
    const std::array<double, 5> left{ a.xyz.x(), a.xyz.y(), a.xyz.z(), a.rot[0], a.rot[1] }, right{ b.xyz.x(), b.xyz.y(), b.xyz.z(), b.rot[0], b.rot[1] };
    return std::memcmp(left.data(), right.data(), sizeof(left)) == 0;
}

}

void finish_move(Move &move)
{
    if (move.type == EMoveType::Wipe) {
        move.width  = GCodeProcessor::Wipe_Width;
        move.height = GCodeProcessor::Wipe_Height;
    }
}

MoveArchive::MoveArchive(std::vector<Vec3d> offsets, bool joints, std::string spill_path)
    : m_offsets(std::move(offsets)), m_joints(joints), m_spill_path(std::move(spill_path))
{
    if (m_spill_path.empty())
        return;
    if ((m_spill = boost::nowide::fopen(m_spill_path.c_str(), "w+b")) == nullptr)
        throw RuntimeError("Cannot create the move file " + m_spill_path);
    m_spill_unlinked = boost::nowide::remove(m_spill_path.c_str()) == 0;
}

MoveArchive::~MoveArchive()
{
    try {
        m_tasks.wait();
    } catch (...) {
    }
    if (m_spill != nullptr) {
        std::fclose(m_spill);
        if (!m_spill_unlinked)
            boost::nowide::remove(m_spill_path.c_str());
    }
}

constexpr int AxisBits = 3, IndexBits = 16 - AxisBits;
static_assert(MoveArchive::block_size <= size_t(1) << IndexBits);

JointPose MoveArchive::expected_joint(const Move &move, int single_precision_axes) const
{
    JointPose joint;
    const Vec3d offset = move.extruder_id < m_offsets.size() ? m_offsets[move.extruder_id] : Vec3d::Zero();
    for (int axis = 0; axis < 3; ++axis) {
        const double thousandths = std::rint((double(move.position[axis]) - offset[axis]) * 1000.);
        const double value       = thousandths / 1000. + 0.;
        joint.xyz[axis]          = single_precision_axes >> axis & 1 ? double(float(value)) : value;
    }
    return joint;
}

MoveArchive::Block &MoveArchive::open(std::unique_ptr<Move[]> moves, std::unique_ptr<JointPose[]> joints)
{
    Block &block      = m_blocks.emplace_back();
    block.open_moves  = std::move(moves);
    block.open_joints = std::move(joints);
    return block;
}

void MoveArchive::close(Block &block, bool finished)
{
    if (!finished)
        std::for_each_n(block.open_moves.get(), block_size, finish_move);
    this->pack(block);
    std::fill_n(block.open_moves.get(), block_size, Move());
    if (block.open_joints)
        std::fill_n(block.open_joints.get(), block_size, JointPose());
    std::lock_guard<std::mutex> lock(m_mutex);
    m_free_moves.emplace_back(std::move(block.open_moves));
    if (block.open_joints)
        m_free_joints.emplace_back(std::move(block.open_joints));
}

void MoveArchive::append(std::unique_ptr<Move[]> moves, std::unique_ptr<JointPose[]> joints, bool finished)
{
    Block &block = this->open(std::move(moves), std::move(joints));
    if (m_pending.load() >= MaxPending) {
        this->close(block, finished);
        return;
    }
    ++m_pending;
    m_tasks.run([this, &block, finished]() {
        this->close(block, finished);
        --m_pending;
    });
}

static std::vector<MoveArchive::Extent> printed_extents(const Move *moves)
{
    std::vector<MoveArchive::Extent> extents;
    size_t                           recent = 0;
    for (const Move *move = moves; move != moves + MoveArchive::block_size; ++move) {
        if (move->type != EMoveType::Extrude || move->extrusion_role == ExtrusionRole::erCustom)
            continue;
        const auto covers = [move](const MoveArchive::Extent &extent) { return extent.state == move->state && extent.extruder == move->extruder_id; };
        if (extents.empty() || !covers(extents[recent])) {
            recent = size_t(std::find_if(extents.begin(), extents.end(), covers) - extents.begin());
            if (recent == extents.size())
                extents.push_back({ move->state, move->extruder_id, move->position.head<2>(), move->position.head<2>() });
        }
        MoveArchive::Extent &extent = extents[recent];
        extent.low  = extent.low.cwiseMin(move->position.head<2>());
        extent.high = extent.high.cwiseMax(move->position.head<2>());
    }
    return extents;
}

void MoveArchive::pack(Block &block)
{
    const Move      *moves  = block.open_moves.get();
    block.extents           = printed_extents(moves);
    const JointPose *joints = block.open_joints.get();
    std::vector<uint8_t> scratch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_scratch.empty()) {
            scratch = std::move(m_scratch.back());
            m_scratch.pop_back();
        }
    }
    scratch.resize(block_size * MaxMoveBytes + sizeof(uint16_t) + PackedSlack);
    block.size = size_t(BlockCoder(m_offsets).pack(moves, block_size, scratch.data()) - scratch.data());
    if (m_spill == nullptr)
        block.bytes = pack_bytes(scratch.data(), block.size);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_spill != nullptr) {
            block.offset = m_spilled;
            this->seek(block.offset);
            if (std::fwrite(scratch.data(), 1, block.size, m_spill) != block.size)
                throw RuntimeError("Cannot write the move file " + m_spill_path + "\nIs the disk full?\n");
            m_spilled += block.size;
        }
        m_scratch.emplace_back(std::move(scratch));
    }
    if (!m_joints)
        return;
    bool      known = false;
    JointPose following;
    for (size_t i = block_size; i-- > 0;) {
        if (!moves[i].timing_only) {
            following = this->expected_joint(moves[i]);
            known     = true;
            if (!same_bits(following, joints[i])) {
                int axes = 0;
                for (int axis = 0; axis < 3; ++axis)
                    axes |= int(following.xyz[axis] != joints[i].xyz[axis]) << axis;
                if (const JointPose rounded = this->expected_joint(moves[i], axes); same_bits(rounded, joints[i])) {
                    block.single_precision.emplace_back(uint16_t(axes << IndexBits | int(i)));
                    following = rounded;
                }
            }
        }
        if (!known || !same_bits(following, joints[i])) {
            block.joints.emplace_back(uint32_t(i), joints[i]);
            following = joints[i];
            known     = true;
        }
    }
    block.single_precision.shrink_to_fit();
    block.joints.shrink_to_fit();
}

void MoveArchive::seek(size_t offset) const
{
#ifdef _WIN32
    const bool placed = _fseeki64(m_spill, int64_t(offset), SEEK_SET) == 0;
#else
    const bool placed = fseeko(m_spill, off_t(offset), SEEK_SET) == 0;
#endif
    if (!placed)
        throw RuntimeError("Cannot seek in the move file " + m_spill_path);
}

void MoveArchive::read(size_t index, Move *moves, JointPose *joints) const
{
    const Block &block = m_blocks[index];
    if (m_spill != nullptr) {
        std::unique_ptr<uint8_t[]> bytes(new uint8_t[block.size]);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            this->seek(block.offset);
            if (std::fread(bytes.get(), 1, block.size, m_spill) != block.size)
                throw RuntimeError("Cannot read the move file " + m_spill_path);
        }
        BlockCoder(m_offsets).unpack(bytes.get(), block_size, moves);
    } else
        BlockCoder(m_offsets).unpack(block.bytes.get(), block_size, moves);
    size_t hint = 0;
    if (m_lines.size() > 0)
        for (size_t i = 0; i < block_size; ++i)
            moves[i].gcode_id = m_lines.remap(moves[i].gcode_id, hint);
    if (joints == nullptr)
        return;
    JointPose following;
    auto      stored  = block.joints.begin();
    auto      rounded = block.single_precision.begin();
    for (size_t i = block_size; i-- > 0;) {
        int axes = 0;
        if (rounded != block.single_precision.end() && (*rounded & ((1 << IndexBits) - 1)) == int(i))
            axes = *rounded++ >> IndexBits;
        if (stored != block.joints.end() && stored->first == i)
            following = (stored++)->second;
        else if (!moves[i].timing_only)
            following = this->expected_joint(moves[i], axes);
        joints[i] = following;
    }
}

MoveReader::MoveReader(const GCodeProcessorResult &result)
    : m_result(result), m_has_joints(result.archive ? result.archive->has_joints() : result.has_joints())
{}

void MoveReader::load(size_t block)
{
    if (m_slots[1 - m_recent].block == block) {
        m_recent = 1 - m_recent;
        return;
    }
    if (m_slots[m_recent].block != size_t(-1))
        m_recent = 1 - m_recent;
    Slot &slot = m_slots[m_recent];
    slot.block = size_t(-1);
    if (m_result.archive == nullptr || block >= m_result.archive->blocks()) {
        slot.moves  = m_result.moves.chunk(block);
        slot.joints = m_has_joints ? m_result.joints.chunk(block) : nullptr;
    } else {
        if (!slot.own_moves)
            slot.own_moves.reset(new Move[block_size]);
        if (m_has_joints && !slot.own_joints)
            slot.own_joints.reset(new JointPose[block_size]);
        m_result.archive->read(block, slot.own_moves.get(), slot.own_joints.get());
        slot.moves  = slot.own_moves.get();
        slot.joints = slot.own_joints.get();
    }
    slot.block = block;
}

}
