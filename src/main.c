/*
 * pot-ocr: a small command line front end for RapidOCRLite.
 *
 * pot 的识别插件通过 utils.run(可执行文件, [参数...]) 调用外部程序，
 * 工作目录就是插件目录。这里读一张图，跑一遍 PP-OCR，把结果按行打到 stdout。
 * 图片解码用 stb_image（public domain，单头文件），只为了不引入 OpenCV。
 *
 * 用法:
 *   pot-ocr -i <图片路径> [-d <模型目录>] [-l <语言>] [-j]
 *
 *   -i  输入图片 (png / jpg / bmp / ppm ...)
 *   -d  模型目录，默认 <可执行文件所在目录>/models
 *   -l  pot 传来的语言码，PP-OCR 是统一模型，这里只做记录
 *   -j  输出 json，默认输出纯文本行
 */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "rapidocrlite/rapidocrlite.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_PNM
#define STBI_NO_STDIO
#include "stb_image.h"

static char g_exe_dir[PATH_MAX];

static void fail(const char *what) {
    const char *err = rpocr_last_error();
    fprintf(stderr, "%s: %s\n", what, err && err[0] ? err : "unknown error");
    exit(1);
}

/* 可执行文件所在目录，模型默认从这里找 */
static void init_exe_dir(const char *argv0) {
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        snprintf(g_exe_dir, sizeof(g_exe_dir), "%s", buf);
    } else if (argv0 && strchr(argv0, '/')) {
        if (!realpath(argv0, g_exe_dir)) {
            fail("realpath");
        }
    } else if (!getcwd(g_exe_dir, sizeof(g_exe_dir))) {
        fail("getcwd");
    }
    char *slash = strrchr(g_exe_dir, '/');
    if (slash && slash != g_exe_dir) {
        *slash = '\0';
    }
}

static unsigned char *read_file(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long size = ftell(fp);
    if (size <= 0) {
        fclose(fp);
        return NULL;
    }
    rewind(fp);
    unsigned char *buf = (unsigned char *)malloc((size_t)size);
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    if (fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *out_len = (size_t)size;
    return buf;
}

static void load_image(const char *path, rpocr_image_buffer *img) {
    size_t len = 0;
    unsigned char *raw = read_file(path, &len);
    if (!raw) {
        fprintf(stderr, "cannot read image: %s\n", path);
        exit(1);
    }
    int w = 0, h = 0, channels = 0;
    unsigned char *pixels = stbi_load_from_memory(raw, (int)len, &w, &h, &channels, 3);
    free(raw);
    if (!pixels) {
        fprintf(stderr, "cannot decode image: %s (%s)\n", path, stbi_failure_reason());
        exit(1);
    }
    img->width = w;
    img->height = h;
    img->rgb = pixels;
}

/* 按行再按列排序：同一行内从左到右，行与行从上到下 */
static int cmp_box(const void *a, const void *b) {
    const rpocr_text_box *x = (const rpocr_text_box *)a;
    const rpocr_text_box *y = (const rpocr_text_box *)b;
    int tolerance = x->bbox_h > 0 ? x->bbox_h / 2 : 1;
    int dy = x->bbox_y - y->bbox_y;
    if (abs(dy) > tolerance) {
        return dy < 0 ? -1 : 1;
    }
    return (x->bbox_x < y->bbox_x) ? -1 : ((x->bbox_x > y->bbox_x) ? 1 : 0);
}

static void print_json(const rpocr_text_box *items, size_t count) {
    fputs("[", stdout);
    for (size_t i = 0; i < count; ++i) {
        if (i) {
            fputs(",", stdout);
        }
        fputs("{\"text\":\"", stdout);
        for (const char *p = items[i].text ? items[i].text : ""; *p; ++p) {
            unsigned char c = (unsigned char)*p;
            if (c == '"' || c == '\\') {
                printf("\\%c", c);
            } else if (c == '\n') {
                fputs("\\n", stdout);
            } else if (c < 0x20) {
                printf("\\u%04x", c);
            } else {
                fputc(c, stdout);
            }
        }
        printf("\",\"confidence\":%.4f,\"box\":[%d,%d,%d,%d]}", items[i].confidence, items[i].bbox_x,
               items[i].bbox_y, items[i].bbox_w, items[i].bbox_h);
    }
    fputs("]\n", stdout);
}

int main(int argc, char **argv) {
    const char *image = NULL;
    const char *models = NULL;
    const char *lang = NULL;
    int as_json = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) {
            image = argv[++i];
        } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            models = argv[++i];
        } else if (strcmp(argv[i], "-l") == 0 && i + 1 < argc) {
            lang = argv[++i];
        } else if (strcmp(argv[i], "-j") == 0) {
            as_json = 1;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("usage: pot-ocr -i <image> [-d <models>] [-l <lang>] [-j]\n");
            return 0;
        } else {
            fprintf(stderr, "unknown argument: %s\n", argv[i]);
            return 2;
        }
    }
    if (!image) {
        fprintf(stderr, "usage: pot-ocr -i <image> [-d <models>] [-l <lang>] [-j]\n");
        return 2;
    }
    (void)lang;

    init_exe_dir(argv[0]);

    char model_dir[PATH_MAX];
    if (models && models[0]) {
        snprintf(model_dir, sizeof(model_dir), "%s", models);
    } else {
        snprintf(model_dir, sizeof(model_dir), "%s/models", g_exe_dir);
    }

    rpocr_options options;
    memset(&options, 0, sizeof(options));
    rpocr_options_init_ex(&options, sizeof(options));
    options.backend = RPOCR_BACKEND_CPU;

    /* 模型目录两种形态：lite（含 meta.json）或 PP-OCR 的 onnx 三件套 */
    char det[PATH_MAX], rec[PATH_MAX], dict[PATH_MAX], meta[PATH_MAX];
    snprintf(det, sizeof(det), "%s/det.onnx", model_dir);
    snprintf(rec, sizeof(rec), "%s/rec.onnx", model_dir);
    snprintf(dict, sizeof(dict), "%s/dict.txt", model_dir);
    snprintf(meta, sizeof(meta), "%s/meta.json", model_dir);

    const char *det_arg = det;
    const char *rec_arg = rec;
    const char *dict_arg = dict;

    FILE *meta_fp = fopen(meta, "rb");
    if (meta_fp) {
        fclose(meta_fp);
        options.model_type = RPOCR_MODEL_LITE;
        det_arg = model_dir;
        rec_arg = NULL;
        dict_arg = NULL;
    }

    rpocr_ocr *ocr = rpocr_create(det_arg, rec_arg, dict_arg, &options);
    if (!ocr) {
        fail("create ocr");
    }

    rpocr_image_buffer loaded;
    memset(&loaded, 0, sizeof(loaded));
    load_image(image, &loaded);
    rpocr_image view = {loaded.width, loaded.height, loaded.rgb};

    rpocr_result result;
    memset(&result, 0, sizeof(result));
    if (rpocr_recognize(ocr, &view, &result) != RPOCR_OK) {
        rpocr_image_free(&loaded);
        rpocr_destroy(ocr);
        fail("recognize");
    }

    if (result.count > 1) {
        qsort(result.items, result.count, sizeof(rpocr_text_box), cmp_box);
    }

    if (as_json) {
        print_json(result.items, result.count);
    } else {
        for (size_t i = 0; i < result.count; ++i) {
            if (result.items[i].text && result.items[i].text[0]) {
                printf("%s\n", result.items[i].text);
            }
        }
    }

    rpocr_result_free(&result);
    rpocr_image_free(&loaded);
    rpocr_destroy(ocr);
    return 0;
}
