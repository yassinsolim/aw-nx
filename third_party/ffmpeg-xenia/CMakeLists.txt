# The XMA2 decoder. Stock FFmpeg only decodes XMA at packet granularity; the
# console's hardware, and so the title's XAudio2, works frame by frame with bit
# offsets. Xenia carries an FFmpeg branch with an "xmaframes" codec for exactly
# that, and this builds the same subset of it Xenia does (its premake lists),
# with Xenia's hand-written config.h in place of FFmpeg's configure step.
#
# The sources are fetched at configure time, like SDL3; nothing here is vendored
# except the handful of generated headers and codec lists, which are Xenia's.
enable_language(C)
include(FetchContent)
# Extracted files take the time of extraction, so a new archive rebuilds what it changed.
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(ffmpeg_xma
    URL https://github.com/has207/FFmpeg/archive/d980192e175e6ff95bcd287af77e16fcb6597974.tar.gz
    URL_HASH SHA256=9237b42a9d27579127ffdba6e952b8a9c0826495d0bcdbfa19e4a71e39fe8974)
FetchContent_MakeAvailable(ffmpeg_xma)
set(FFMPEG_SRC "${ffmpeg_xma_SOURCE_DIR}")

# wmaprodec.c, which holds the xmaframes codec, is built from a copy changed in
# four places. A stream decodes to the same samples (on Arm to within the last
# digit of a float, as the multiplies and adds pair up differently). The archive
# is pinned, so a text that is not found means it moved, and stops the build.
file(READ "${FFMPEG_SRC}/libavcodec/wmaprodec.c" XMAFRAMES_TEXT)
function(xmaframes_replace old new)
    # This file may have come with CRLF line ends; FFmpeg's has none.
    string(REPLACE "\r" "" old "${old}")
    string(REPLACE "\r" "" new "${new}")
    string(FIND "${XMAFRAMES_TEXT}" "${old}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "wmaprodec.c no longer has the text to replace:\n${old}")
    endif()
    string(REPLACE "${old}" "${new}" text "${XMAFRAMES_TEXT}")
    set(XMAFRAMES_TEXT "${text}" PARENT_SCOPE)
endfunction()

# An XMA frame is 512 samples. The larger blocks are WMA Pro's, which nothing
# here plays (its larger streams are refused when opened): their four transforms
# were built on every open, and their buffers were most of a decoder's 460 KB.
xmaframes_replace([[#define WMAPRO_BLOCK_MAX_BITS 13 ]] [[#define WMAPRO_BLOCK_MAX_BITS  9 ]])

# The scale of a band, 10^(exp/20) of an integer: a table in place of exp2.
xmaframes_replace([[static av_cold void decode_init_static(void)
{
]] [[#define BAND_SCALE_MIN (-256)
#define BAND_SCALE_MAX 255
static float band_scales[BAND_SCALE_MAX - BAND_SCALE_MIN + 1];

static av_always_inline float band_scale(int exp)
{
    if (exp < BAND_SCALE_MIN || exp > BAND_SCALE_MAX)
        return ff_exp10(exp / 20.0);
    return band_scales[exp - BAND_SCALE_MIN];
}

static av_cold void decode_init_static(void)
{
    for (int i = BAND_SCALE_MIN; i <= BAND_SCALE_MAX; i++)
        band_scales[i - BAND_SCALE_MIN] = ff_exp10(i / 20.0);

]])
xmaframes_replace([[ = ff_exp10(exp / 20.0);
                int start]] [[ = band_scale(exp);
                int start]])

# Two channels, all a stream has here: a loop the compiler can turn into vectors.
xmaframes_replace([[                    /** multiply values with the decorrelation_matrix */
                    for (y = sfb[0]; y < FFMIN(sfb[1], s->subframe_len); y++) {]]
[[                    if (num_channels == 2) {
                        float *restrict a = ch_data[0];
                        float *restrict b = ch_data[1];
                        const float *m = s->chgroup[i].decorrelation_matrix;
                        const float aa = m[0], ab = m[1], ba = m[2], bb = m[3];
                        const int end = FFMIN(sfb[1], s->subframe_len);
                        for (y = sfb[0]; y < end; y++) {
                            const float x = a[y], z = b[y];
                            a[y] = x * aa + z * ab;
                            b[y] = x * ba + z * bb;
                        }
                        continue;
                    }
                    /** multiply values with the decorrelation_matrix */
                    for (y = sfb[0]; y < FFMIN(sfb[1], s->subframe_len); y++) {]])

# The codec had no flush, so avcodec_flush_buffers left the last frame's second
# half to be mixed into the next voice. Flushed, it is as when it was opened.
xmaframes_replace([[const FFCodec ff_xmaframes_decoder = {
]] [[static av_cold void xmaframes_flush(AVCodecContext *avctx)
{
    WMAProDecodeCtx *s = avctx->priv_data;

    for (int i = 0; i < s->nb_channels; i++) {
        memset(&s->channel[i], 0, sizeof(s->channel[i]));
        s->channel[i].prev_block_len = s->samples_per_frame;
    }
    s->packet_loss = 1;
    s->skip_frame = 0;
    s->trim_start = s->trim_end = 0;
}

const FFCodec ff_xmaframes_decoder = {
    .flush          = xmaframes_flush,
]])
set(XMAFRAMES_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/xmaframes/wmaprodec.c")
# Written only when it differs, so that configuring again rebuilds nothing.
file(CONFIGURE OUTPUT "${XMAFRAMES_SOURCE}" CONTENT "${XMAFRAMES_TEXT}" @ONLY NEWLINE_STYLE LF)

set(FFMPEG_SOURCES
    ${FFMPEG_SRC}/libavcodec/aactab.c
    ${FFMPEG_SRC}/libavcodec/ac3_parser.c
    ${FFMPEG_SRC}/libavcodec/adts_parser.c
    ${FFMPEG_SRC}/libavcodec/allcodecs.c
    ${FFMPEG_SRC}/libavcodec/avcodec.c
    ${FFMPEG_SRC}/libavcodec/avdct.c
    ${FFMPEG_SRC}/libavcodec/bitstream.c
    ${FFMPEG_SRC}/libavcodec/bitstream_filters.c
    ${FFMPEG_SRC}/libavcodec/bsf.c
    ${FFMPEG_SRC}/libavcodec/bsf/null.c
    ${FFMPEG_SRC}/libavcodec/codec_desc.c
    ${FFMPEG_SRC}/libavcodec/codec_par.c
    ${FFMPEG_SRC}/libavcodec/d3d11va.c
    ${FFMPEG_SRC}/libavcodec/dct32_fixed.c
    ${FFMPEG_SRC}/libavcodec/dct32_float.c
    ${FFMPEG_SRC}/libavcodec/decode.c
    ${FFMPEG_SRC}/libavcodec/dirac.c
    ${FFMPEG_SRC}/libavcodec/dv_profile.c
    ${FFMPEG_SRC}/libavcodec/encode.c
    ${FFMPEG_SRC}/libavcodec/exif.c
    ${FFMPEG_SRC}/libavcodec/faandct.c
    ${FFMPEG_SRC}/libavcodec/faanidct.c
    ${FFMPEG_SRC}/libavcodec/fdctdsp.c
    ${FFMPEG_SRC}/libavcodec/get_buffer.c
    ${FFMPEG_SRC}/libavcodec/idctdsp.c
    ${FFMPEG_SRC}/libavcodec/imgconvert.c
    ${FFMPEG_SRC}/libavcodec/jfdctfst.c
    ${FFMPEG_SRC}/libavcodec/jfdctint.c
    ${FFMPEG_SRC}/libavcodec/jni.c
    ${FFMPEG_SRC}/libavcodec/jrevdct.c
    ${FFMPEG_SRC}/libavcodec/mathtables.c
    ${FFMPEG_SRC}/libavcodec/mediacodec.c
    ${FFMPEG_SRC}/libavcodec/mpeg12framerate.c
    ${FFMPEG_SRC}/libavcodec/mpegaudio.c
    ${FFMPEG_SRC}/libavcodec/mpegaudiodata.c
    ${FFMPEG_SRC}/libavcodec/mpegaudiodec_common.c
    ${FFMPEG_SRC}/libavcodec/mpegaudiodec_fixed.c
    ${FFMPEG_SRC}/libavcodec/mpegaudiodec_float.c
    ${FFMPEG_SRC}/libavcodec/mpegaudiodecheader.c
    ${FFMPEG_SRC}/libavcodec/mpegaudiodsp.c
    ${FFMPEG_SRC}/libavcodec/mpegaudiodsp_data.c
    ${FFMPEG_SRC}/libavcodec/mpegaudiodsp_fixed.c
    ${FFMPEG_SRC}/libavcodec/mpegaudiodsp_float.c
    ${FFMPEG_SRC}/libavcodec/mpegaudio_parser.c
    ${FFMPEG_SRC}/libavcodec/mpegaudiotabs.c
    ${FFMPEG_SRC}/libavcodec/options.c
    ${FFMPEG_SRC}/libavcodec/packet.c
    ${FFMPEG_SRC}/libavcodec/parser.c
    ${FFMPEG_SRC}/libavcodec/parsers.c
    ${FFMPEG_SRC}/libavcodec/profiles.c
    ${FFMPEG_SRC}/libavcodec/pthread.c
    ${FFMPEG_SRC}/libavcodec/pthread_frame.c
    ${FFMPEG_SRC}/libavcodec/pthread_slice.c
    ${FFMPEG_SRC}/libavcodec/qsv_api.c
    ${FFMPEG_SRC}/libavcodec/raw.c
    ${FFMPEG_SRC}/libavcodec/simple_idct.c
    ${FFMPEG_SRC}/libavcodec/sinewin.c
    ${FFMPEG_SRC}/libavcodec/threadprogress.c
    ${FFMPEG_SRC}/libavcodec/tiff_common.c
    ${FFMPEG_SRC}/libavcodec/utils.c
    ${FFMPEG_SRC}/libavcodec/vlc.c
    ${FFMPEG_SRC}/libavcodec/vorbis_parser.c
    ${FFMPEG_SRC}/libavcodec/wma.c
    ${FFMPEG_SRC}/libavcodec/wma_common.c
    ${FFMPEG_SRC}/libavcodec/wmadec.c
    ${FFMPEG_SRC}/libavcodec/wma_freqs.c
    ${XMAFRAMES_SOURCE}
    ${FFMPEG_SRC}/libavcodec/x86/constants.c
    ${FFMPEG_SRC}/libavcodec/x86/fdct.c
    ${FFMPEG_SRC}/libavcodec/x86/fdctdsp_init.c
    ${FFMPEG_SRC}/libavcodec/x86/idctdsp_init.c
    ${FFMPEG_SRC}/libavcodec/x86/mpegaudiodsp.c
    ${FFMPEG_SRC}/libavcodec/xiph.c
    ${FFMPEG_SRC}/libavutil/adler32.c
    ${FFMPEG_SRC}/libavutil/aes.c
    ${FFMPEG_SRC}/libavutil/aes_ctr.c
    ${FFMPEG_SRC}/libavutil/audio_fifo.c
    ${FFMPEG_SRC}/libavutil/avsscanf.c
    ${FFMPEG_SRC}/libavutil/avstring.c
    ${FFMPEG_SRC}/libavutil/base64.c
    ${FFMPEG_SRC}/libavutil/blowfish.c
    ${FFMPEG_SRC}/libavutil/bprint.c
    ${FFMPEG_SRC}/libavutil/buffer.c
    ${FFMPEG_SRC}/libavutil/camellia.c
    ${FFMPEG_SRC}/libavutil/cast5.c
    ${FFMPEG_SRC}/libavutil/channel_layout.c
    ${FFMPEG_SRC}/libavutil/container_fifo.c
    ${FFMPEG_SRC}/libavutil/cpu.c
    ${FFMPEG_SRC}/libavutil/crc.c
    ${FFMPEG_SRC}/libavutil/csp.c
    ${FFMPEG_SRC}/libavutil/des.c
    ${FFMPEG_SRC}/libavutil/dict.c
    ${FFMPEG_SRC}/libavutil/display.c
    ${FFMPEG_SRC}/libavutil/dovi_meta.c
    ${FFMPEG_SRC}/libavutil/downmix_info.c
    ${FFMPEG_SRC}/libavutil/encryption_info.c
    ${FFMPEG_SRC}/libavutil/error.c
    ${FFMPEG_SRC}/libavutil/eval.c
    ${FFMPEG_SRC}/libavutil/fifo.c
    ${FFMPEG_SRC}/libavutil/file.c
    ${FFMPEG_SRC}/libavutil/file_open.c
    ${FFMPEG_SRC}/libavutil/film_grain_params.c
    ${FFMPEG_SRC}/libavutil/fixed_dsp.c
    ${FFMPEG_SRC}/libavutil/float_dsp.c
    ${FFMPEG_SRC}/libavutil/float_scalarproduct.c
    ${FFMPEG_SRC}/libavutil/frame.c
    ${FFMPEG_SRC}/libavutil/hash.c
    ${FFMPEG_SRC}/libavutil/hdr_dynamic_metadata.c
    ${FFMPEG_SRC}/libavutil/hmac.c
    ${FFMPEG_SRC}/libavutil/hwcontext.c
    ${FFMPEG_SRC}/libavutil/iamf.c
    ${FFMPEG_SRC}/libavutil/imgutils.c
    ${FFMPEG_SRC}/libavutil/integer.c
    ${FFMPEG_SRC}/libavutil/intmath.c
    ${FFMPEG_SRC}/libavutil/lfg.c
    ${FFMPEG_SRC}/libavutil/lls.c
    ${FFMPEG_SRC}/libavutil/log2_tab.c
    ${FFMPEG_SRC}/libavutil/log.c
    ${FFMPEG_SRC}/libavutil/mastering_display_metadata.c
    ${FFMPEG_SRC}/libavutil/mathematics.c
    ${FFMPEG_SRC}/libavutil/md5.c
    ${FFMPEG_SRC}/libavutil/mem.c
    ${FFMPEG_SRC}/libavutil/murmur3.c
    ${FFMPEG_SRC}/libavutil/opt.c
    ${FFMPEG_SRC}/libavutil/parseutils.c
    ${FFMPEG_SRC}/libavutil/pixdesc.c
    ${FFMPEG_SRC}/libavutil/pixelutils.c
    ${FFMPEG_SRC}/libavutil/random_seed.c
    ${FFMPEG_SRC}/libavutil/rational.c
    ${FFMPEG_SRC}/libavutil/rc4.c
    ${FFMPEG_SRC}/libavutil/refstruct.c
    ${FFMPEG_SRC}/libavutil/reverse.c
    ${FFMPEG_SRC}/libavutil/ripemd.c
    ${FFMPEG_SRC}/libavutil/samplefmt.c
    ${FFMPEG_SRC}/libavutil/sha512.c
    ${FFMPEG_SRC}/libavutil/sha.c
    ${FFMPEG_SRC}/libavutil/side_data.c
    ${FFMPEG_SRC}/libavutil/slicethread.c
    ${FFMPEG_SRC}/libavutil/spherical.c
    ${FFMPEG_SRC}/libavutil/stereo3d.c
    ${FFMPEG_SRC}/libavutil/tea.c
    ${FFMPEG_SRC}/libavutil/threadmessage.c
    ${FFMPEG_SRC}/libavutil/time.c
    ${FFMPEG_SRC}/libavutil/timecode.c
    ${FFMPEG_SRC}/libavutil/timecode_internal.c
    ${FFMPEG_SRC}/libavutil/timestamp.c
    ${FFMPEG_SRC}/libavutil/tree.c
    ${FFMPEG_SRC}/libavutil/twofish.c
    ${FFMPEG_SRC}/libavutil/tx.c
    ${FFMPEG_SRC}/libavutil/tx_double.c
    ${FFMPEG_SRC}/libavutil/tx_float.c
    ${FFMPEG_SRC}/libavutil/tx_int32.c
    ${FFMPEG_SRC}/libavutil/utils.c
    ${FFMPEG_SRC}/libavutil/video_enc_params.c
    ${FFMPEG_SRC}/libavutil/x86/cpu.c
    ${FFMPEG_SRC}/libavutil/x86/fixed_dsp_init.c
    ${FFMPEG_SRC}/libavutil/x86/float_dsp_init.c
    ${FFMPEG_SRC}/libavutil/x86/imgutils_init.c
    ${FFMPEG_SRC}/libavutil/x86/lls_init.c
    ${FFMPEG_SRC}/libavutil/x86/tx_float_init.c
    ${FFMPEG_SRC}/libavutil/xga_font_data.c
    ${FFMPEG_SRC}/libavutil/xtea.c
)

# The x86 files are only reachable where config.h says the machine is x86,
# and on anything else they do not compile at all. Off the list they go.
set(MW2_FFMPEG_PORTABLE OFF)
if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|i[3-6]86)$")
    list(FILTER FFMPEG_SOURCES EXCLUDE REGEX "/x86/")
    set(MW2_FFMPEG_PORTABLE ON)
endif()

add_library(ffmpeg_xma STATIC ${FFMPEG_SOURCES})
# The loops over the samples; -O2 leaves some of them scalar.
set_property(SOURCE "${XMAFRAMES_SOURCE}" ${FFMPEG_SRC}/libavutil/float_dsp.c
    APPEND PROPERTY COMPILE_OPTIONS "$<$<NOT:$<CONFIG:Debug>>:-O3>")

if(MW2_FFMPEG_PORTABLE)
    # config.h recognises the machine it is compiled on and turns that
    # architecture's own code paths on: on arm64 it sets ARCH_AARCH64, and
    # the decoder then calls ff_float_dsp_init_aarch64, ff_mpadsp_init_aarch64
    # and the rest -- which live in files this subset does not carry. Xenia
    # never built for a phone, so they were never on the list, and they do
    # not come alone: each is a shim over hand-written NEON assembly whose
    # own .S files expect a configure script's worth of feature macros.
    #
    # So the architecture is made anonymous instead and FFmpeg falls back to
    # the portable C it is written around. This config.h stands in front of
    # Xenia's and says so; Xenia's is still what everything else comes from.
    # The one exception is MW2_FFMPEG_NEON_DSP, below.
    set(MW2_FFMPEG_PORTABLE_DIR "${CMAKE_CURRENT_BINARY_DIR}/portable")
    file(MAKE_DIRECTORY "${MW2_FFMPEG_PORTABLE_DIR}")
    # Relative to this header: an MSYS CMake's absolute paths (/f/...) are
    # not ones a Windows compiler opens (switch/windows/build.ps1).
    file(RELATIVE_PATH MW2_FFMPEG_XENIA_CONFIG "${MW2_FFMPEG_PORTABLE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/config.h")
    file(WRITE "${MW2_FFMPEG_PORTABLE_DIR}/config.h"
"/* Generated by ${CMAKE_CURRENT_LIST_FILE}. Do not edit. */
#ifndef MW2_FFMPEG_PORTABLE_CONFIG_H
#define MW2_FFMPEG_PORTABLE_CONFIG_H

#include \"${MW2_FFMPEG_XENIA_CONFIG}\"

/* No architecture: the generic C in every dispatch site. */
#undef  ARCH_AARCH64
#define ARCH_AARCH64 0
#undef  ARCH_ARM
#define ARCH_ARM 0
#undef  ARCH_RISCV
#define ARCH_RISCV 0
#undef  ARCH_LOONGARCH
#define ARCH_LOONGARCH 0
#undef  ARCH_LOONGARCH64
#define ARCH_LOONGARCH64 0

/* ...and so none of its hand-written code either. */
#undef  HAVE_NEON
#define HAVE_NEON 0
#undef  HAVE_NEON_EXTERNAL
#define HAVE_NEON_EXTERNAL 0
#undef  HAVE_NEON_INLINE
#define HAVE_NEON_INLINE 0
#undef  HAVE_INTRINSICS_NEON
#define HAVE_INTRINSICS_NEON 0
#undef  HAVE_ARMV8
#define HAVE_ARMV8 0
#undef  HAVE_ARMV8_EXTERNAL
#define HAVE_ARMV8_EXTERNAL 0
#undef  HAVE_ARMV8_INLINE
#define HAVE_ARMV8_INLINE 0
#undef  HAVE_VFP
#define HAVE_VFP 0
#undef  HAVE_VFP_EXTERNAL
#define HAVE_VFP_EXTERNAL 0
#undef  HAVE_VFP_INLINE
#define HAVE_VFP_INLINE 0
#undef  HAVE_RVV
#define HAVE_RVV 0

/* Set only on float_dsp.c, tx.c and their aarch64 files (MW2_FFMPEG_NEON_DSP):
 * these two dispatch sites have their NEON. */
#ifdef MW2_FFMPEG_NEON_DSP
#undef  ARCH_AARCH64
#define ARCH_AARCH64 1
#undef  HAVE_NEON
#define HAVE_NEON 1
#undef  HAVE_NEON_EXTERNAL
#define HAVE_NEON_EXTERNAL 1
#endif

#endif
")
    target_include_directories(ffmpeg_xma BEFORE PRIVATE "${MW2_FFMPEG_PORTABLE_DIR}")
    message(STATUS "XMA decoder: portable C (${CMAKE_SYSTEM_PROCESSOR})")
endif()

# The decoder spends its time in Huffman reading (C everywhere), the inverse
# transform (libavutil/tx) and float vector multiplies and the window
# (libavutil/float_dsp). The last two have aarch64 NEON in files fetched with
# the rest, so the 64-bit Arm builds other than Android, Apple and Windows (the
# Switch, and Linux for testing) carry it. Nothing uses it unless the program
# calls av_force_cpu_flags(AV_CPU_FLAG_NEON): the portable libavutil/cpu.c
# reports no features (runtime/apu/xma.cpp, MW2_XMA_NEON).
if(MW2_FFMPEG_PORTABLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$"
        AND NOT ANDROID AND NOT APPLE AND NOT WIN32)
    enable_language(ASM)
    set(MW2_FFMPEG_NEON_SOURCES
        ${FFMPEG_SRC}/libavutil/aarch64/float_dsp_init.c
        ${FFMPEG_SRC}/libavutil/aarch64/float_dsp_neon.S
        ${FFMPEG_SRC}/libavutil/aarch64/tx_float_init.c
        ${FFMPEG_SRC}/libavutil/aarch64/tx_float_neon.S)
    target_sources(ffmpeg_xma PRIVATE ${MW2_FFMPEG_NEON_SOURCES})
    set_property(SOURCE ${FFMPEG_SRC}/libavutil/float_dsp.c ${FFMPEG_SRC}/libavutil/tx.c
        ${MW2_FFMPEG_NEON_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS MW2_FFMPEG_NEON_DSP)
    target_compile_definitions(ffmpeg_xma PUBLIC MW2_XMA_HAS_NEON=1)
    message(STATUS "XMA decoder: NEON transform and vector loops built in (off until MW2_XMA_NEON=1)")
endif()
target_include_directories(ffmpeg_xma
    PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}" "${FFMPEG_SRC}"
    PRIVATE "${FFMPEG_SRC}/libavcodec")
target_compile_definitions(ffmpeg_xma PRIVATE
    HAVE_AV_CONFIG_H _ISOC11_SOURCE _FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE
    _POSIX_C_SOURCE=200112 _XOPEN_SOURCE=600 _GNU_SOURCE PIC)
# Third-party C; its warnings are not ours to fix.
# Newer clang makes an incompatible pointer an error; FFmpeg's codec tables rely on it.
target_compile_options(ffmpeg_xma PRIVATE -w -std=gnu17 -fno-strict-aliasing -fomit-frame-pointer
    -Wno-error=incompatible-pointer-types)
set_target_properties(ffmpeg_xma PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT WIN32 AND NOT ANDROID)
    target_link_libraries(ffmpeg_xma PUBLIC pthread m)
elseif(ANDROID)
    # bionic carries pthread and libm inside libc.
    target_link_libraries(ffmpeg_xma PUBLIC m)
elseif(WIN32)
    # libavutil's random seed.
    target_link_libraries(ffmpeg_xma PUBLIC bcrypt)
endif()
