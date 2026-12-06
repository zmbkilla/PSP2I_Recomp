#ifndef PSP2I_GLBREAD_H
#define PSP2I_GLBREAD_H

#include <stddef.h>
#include <stdint.h>

typedef enum { JS_NULL, JS_BOOL, JS_NUM, JS_STR, JS_ARR, JS_OBJ } js_type;
typedef struct js js;
struct js {
    js_type type;
    double num;
    char *str;
    char *key;
    js *kids;
    int n;
};

typedef struct {
    js *root;
    uint8_t *bin;
    size_t nbin;
    uint8_t *file;
} glb;

int  glb_load(const char *path, glb *g);
void glb_free(glb *g);

js *js_get(const js *o, const char *key);
js *js_at(const js *a, int i);
int  js_int(const js *v, int dflt);
double js_num(const js *v, double dflt);
const char *js_str(const js *v);

float *glb_floats(const glb *g, int index, int *count, int *ncomp);
uint32_t *glb_uints(const glb *g, int index, int *count, int *ncomp);
uint8_t *glb_image_rgba(const glb *g, int index, int *w, int *h);
const uint8_t *glb_image_bytes(const glb *g, int index, size_t *len);

uint8_t *png_decode(const uint8_t *p, size_t n, int *w, int *h);
#endif
