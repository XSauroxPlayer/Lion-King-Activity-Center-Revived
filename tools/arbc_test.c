/* Test of our ARBC decoder (wrapper/src/video.c) through Video for Windows, as the game's films use it:
       arbc_test <film.avi> <out.rgb>      all the frames, 24-bit RGB, top-down (tools/arbc_check.py compares them) */
#include "../wrapper/src/video.c"
#include <stdio.h>
#include <stdarg.h>

HMODULE g_winmm;
int g_log_level = 0;
void log_line(const char *fmt, ...) { va_list a; va_start(a, fmt); vfprintf(stderr, fmt, a); va_end(a); fputc('\n', stderr); }
void hook_new_modules(void) { }
BOOL hook_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig) { return 0; }

int main(int argc, char **argv)
{
    IAVIStream *s;
    if (argc != 3) return 2;
    AVIFileInit();
    if (AVIStreamOpenFromFileA(&s, argv[1], streamtypeVIDEO, 0, OF_READ, NULL)) return fprintf(stderr, "cannot open %s\n", argv[1]), 1;
    LONG size = 0, n = AVIStreamLength(s);
    AVIStreamFormatSize(s, 0, &size);
    BITMAPINFOHEADER *in = calloc(1, size + 1024), *out = calloc(1, 2048);
    AVIStreamReadFormat(s, 0, in, &size);
    if (!ICInstall(ICTYPE_VIDEO, FCC_ARBC, (LPARAM)arbc_driver, NULL, ICINSTALL_FUNCTION)) return fprintf(stderr, "ICInstall\n"), 1;
    HIC ic = ICLocate(ICTYPE_VIDEO, FCC_ARBC, in, NULL, ICMODE_DECOMPRESS);
    if (!ic) return fprintf(stderr, "no decoder\n"), 1;
    ICDecompressGetFormat(ic, in, out);
    if (ICDecompressBegin(ic, in, out)) return fprintf(stderr, "begin\n"), 1;
    int w = in->biWidth, h = in->biHeight, stride = (w + 3) & ~3;
    BYTE *buf = malloc(4 << 20), *pix = malloc(stride * h), *row = malloc(w * 3);
    const RGBQUAD *pal = (RGBQUAD *)(out + 1);
    FILE *f = fopen(argv[2], "wb");
    for (LONG i = 0; i < n; i++) {
        LONG got = 0;
        AVIStreamRead(s, i, 1, buf, 4 << 20, &got, NULL);
        in->biSizeImage = got;
        if (got <= 10) continue;    /* the same picture again: ffmpeg gives nothing for these */
        if (ICDecompress(ic, 0, in, buf, out, pix)) return fprintf(stderr, "frame %ld\n", i), 1;
        for (int y = h - 1; y >= 0; y--) {
            for (int x = 0; x < w; x++) {
                RGBQUAD c = pal[pix[y * stride + x]];
                row[x * 3] = c.rgbRed, row[x * 3 + 1] = c.rgbGreen, row[x * 3 + 2] = c.rgbBlue;
            }
            fwrite(row, 3, w, f);
        }
    }
    fclose(f);
    printf("%ld frames %dx%d\n", n, w, h);
    return 0;
}
