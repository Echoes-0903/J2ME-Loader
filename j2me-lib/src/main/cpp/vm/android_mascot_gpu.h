// Included after the Micro3D queue definitions. Each strip is one half
// of a projected triangle, in the original painter's order.
#include "android_canvas.h"
#include <nj2me/nj_gfx_gles2.h>
#include <GLES3/gl3.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

nj_gles2 *android_mascot_context(nj_vm *, nj_surface *);
int android_mascot_target(nj_vm *);
GLuint android_shader(nj_gles2 *, unsigned, const char *);
int android_mascot_edges(nj_surface *, int, int, int, int, const nj_mascot_vertex *,
                         nj_u4, const nj_mascot_texture *, int, int, int, nj_s4 *);

static int mascot_program(nj_gles2 *backend, struct MascotGpu *gpu) {
    const char *extensions = (const char *)glGetString(GL_EXTENSIONS);
    const char *fetch = extensions ? strstr(extensions, "GL_EXT_shader_framebuffer_fetch") : NULL;
    if (fetch) {
        char end = fetch[sizeof("GL_EXT_shader_framebuffer_fetch")-1];
        gpu->fetch = !end || end == ' ';
    }
    // Cover a conservative trapezoid. The fragment shader applies the exact
    // fixed-point left inclusive, right exclusive scanline limits.
    const char *vs =
        "#version 300 es\n"
        "precision highp int;uniform vec2 size;"
        "layout(location=0)in ivec4 edge;"
        "layout(location=1)in ivec4 start;layout(location=2)in ivec4 stepX;"
        "layout(location=3)in ivec4 stepY;"
        "flat out ivec4 e,a,b,c;"
        "void main(){e=edge;a=start;b=stepX;c=stepY;"
        "int top=a.w&65535;int y=gl_VertexID<2?top:(a.w>>16);bool right=(gl_VertexID&1)!=0;"
        "ivec2 line=right?e.zw:e.xy;"
        "float x=(float(line.x)+float(line.y)*(float(y-top)-0.5))/4096.0;"
        "gl_Position=vec4(vec2(x+(right?1.0:-2.0),float(y))*2.0/size-1.0,0.,1.);}";
    const char *fs =
        "precision highp float;precision highp int;uniform highp usampler2D atlas;"
        "flat in ivec4 e,a,b,c;\n"
        "#ifdef FETCH\nlayout(location=0)inout vec4 pixel;\n#else\nout vec4 pixel;\n#endif\n"
        "uvec4 read4(int i){return texelFetch(atlas,ivec2(i&255,i>>8),0);}"
        "void main(){int x=int(gl_FragCoord.x),y=int(gl_FragCoord.y)-(a.w&65535);"
        "int left=e.x+e.y*y,right=e.z+e.w*y;"
        "if(x<(left>>12)||x>=(right>>12))discard;"
        "uvec3 rgb;"
        "int palette=(b.w>>8)-1;if(palette<0)rgb=uvec3(a.x>>16,a.x>>8,a.x)&255u;"
        "else {int t=4096-(left&4095);"
        // Split the fixed-point product to avoid overflowing a signed int.
        "ivec3 p=a.xyz+c.xyz*y+(b.xyz>>12)*t+(((b.xyz&4095)*t)>>12)+b.xyz*(x-(left>>12));"
        "int idx=((int(uint(p.y>>12)<<(b.w&15)))|(p.x>>12))&c.w;"
        "int key=int(read4(palette+256+(idx>>2))[idx&3]);"
        "if(key==0&&(b.w&16)!=0)discard;"
        "rgb=read4(palette+key).bgr;"
        "if((b.w&32)!=0)rgb=(rgb*uint((p.z>>12)&31))/31u;}"
        "\n#ifdef FETCH\nif((b.w&192)==64)rgb=(rgb+uvec3(pixel.rgb*255.0+0.5))>>1;\n#endif\n"
        "pixel=vec4(vec3(rgb)/255.0,1.0);}";
    char source[3072];
    snprintf(source, sizeof(source), "#version 300 es\n%s%s",
             gpu->fetch ? "#extension GL_EXT_shader_framebuffer_fetch : require\n#define FETCH\n" : "", fs);
    GLuint vert = android_shader(backend, GL_VERTEX_SHADER, vs);
    GLuint frag = android_shader(backend, GL_FRAGMENT_SHADER, source);
    GLuint program = glCreateProgram();
    if (vert && frag && program) {
        glAttachShader(program, vert);
        glAttachShader(program, frag);
        glLinkProgram(program);
    }
    glDeleteShader(vert);
    glDeleteShader(frag);
    GLint ok = 0;
    if (program) glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        glDeleteProgram(program);
        return 0;
    }
    gpu->program = program;
    glGenBuffers(3, gpu->buffer);
    glGenVertexArrays(3, gpu->vao);
    for (int i = 0; i < 3; ++i) {
        if (!gpu->vao[i] || !gpu->buffer[i]) return 0;
        glBindVertexArray(gpu->vao[i]);
        glBindBuffer(GL_ARRAY_BUFFER, gpu->buffer[i]);
        for (GLuint k = 0; k < 4; k++) {
            glEnableVertexAttribArray(k);
            glVertexAttribIPointer(k,4,GL_INT,16*sizeof(nj_s4),(void *)(uintptr_t)(k*16));
            glVertexAttribDivisor(k,1);
        }
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER,0);
    gpu->size_location = glGetUniformLocation(program,"size");
    return glGetError() == GL_NO_ERROR;
}

static int android_mascot_draw(nj_vm *vm, nj_surface *dst, int x1, int y1, int x2, int y2,
                               const m3_qprim *queue, nj_u4 *order, nj_u4 n, nj_ref refs) {
    Runtime *rt = vm->port->ud;
    struct MascotGpu *gpu = &rt->mascot;
    // Small scenes cost less in software. Once the Canvas is resident,
    // keep even tiny follow-up draws on the GPU to avoid a round trip.
    gpu->last_flush = vm->gfx_calls;
    if (rt->gpu_disabled || gpu->disabled || gpu->heavy_hud || (n < 768 && !rt->gpu_canvas) || n > 4096 ||
        x1 >= x2 || y1 >= y2 || x2 > dst->width || y2 > dst->height) return 0;
    int textures = 0, half = 0;
    for (nj_u4 i = 0; i < n; ++i) {
        const m3_qprim *q = queue+i;
        if ((q->kind_signs&3) != 3 || q->environment || (q->material & NJ_MASCOT_MAT_BLEND_ADD) ||
            ((q->material & NJ_MASCOT_MAT_LIGHTING) && (!q->texture || (q->toon&1)))) return 0;
        half |= q->material & NJ_MASCOT_MAT_BLEND_HALF;
        if (q->texture > textures) textures = q->texture;
    }
    if (!textures || textures > 16) return 0;
    nj_mascot_texture views[16];
    int offsets[16], bytes = 0;
    for (int i = 0; i < textures; ++i) {
        nj_ref tex = nj_array_get_ref(refs, i);
        if (!tex || nj_mascot_texture_view(nj_array_data(tex), nj_array_length(tex), views+i) != NJ_MR_OK ||
            !(views[i].flags & NJ_MR_TEX_MODEL)) return 0;
        offsets[i] = bytes/4;
        bytes += 1024 + ((views[i].len_mask+4)&~3);
        if (bytes > 1024*1024) return 0;
    }
    nj_gles2 *backend = android_mascot_context(vm, dst);
    if (!backend) return 0;
    if (!gpu->program && !mascot_program(backend,gpu)) goto disable;
    if (half && !gpu->fetch) return 0;
    if (n > gpu->capacity) {
        int count = (n+255)&~255;
        nj_s4 *buf = realloc(gpu->segments, count*2*16*sizeof(nj_s4));
        if (!buf) return 0;
        gpu->segments = buf;
        gpu->capacity = count;
    }
    // The streaming slot handles changing scenes and small HUD batches.
    // Stable-size single-atlas scenes often alternate between two poses.
    int clip[] = {x1, y1, x2, y2};
    unsigned slot = 0;
    int count = 0;
    if (n >= 768 && textures == 1) {
        if (n == gpu->last_size) {
            for (unsigned i = 0; i < 2; ++i) {
                struct MascotBatch *batch = &gpu->batches[i];
                if (batch->size != n || batch->width_bit != views[0].width_bit ||
                    batch->len_mask != views[0].len_mask || memcmp(batch->clip, clip, sizeof(clip)) ||
                    memcmp(batch->queue, queue, n * sizeof(*queue))) continue;
                slot = i + 1;
                count = batch->segments;
                break;
            }
            if (!slot) slot = 1 + (gpu->next_batch++ & 1);
        }
        gpu->last_size = n;
    }
    if (!count) {
        m3_order_sort(order, n, queue);
        for (nj_u4 i = 0; i < n; ++i) {
            const m3_qprim *q = &queue[order[i]];
            int index = q->texture-1, flags = q->texture ? NJ_MR_TEXTURED : 0;
            if (q->material & NJ_MASCOT_MAT_COLORKEY) flags |= NJ_MR_COLORKEY;
            if (q->material & NJ_MASCOT_MAT_LIGHTING) {
                flags |= NJ_MR_SHADED;
                if (!(q->material & NJ_MASCOT_MAT_FLAT_NORMAL)) flags |= NJ_MR_LIGHTING;
            }
            nj_mascot_vertex v[3];
            for (int j = 0; j < 3; ++j) {
                const m3_qv *p = q->v+j;
                v[j] = (nj_mascot_vertex){p->x,p->y,p->u,p->v,p->light};
            }
            count += android_mascot_edges(dst,x1,y1,x2,y2,v,q->color,index<0?NULL:views+index,
                                          flags,(q->material>>1)&3,index<0?-1:offsets[index],
                                          gpu->segments + count*16);
        }
        if (!count) return 1;

        if (slot) {
            struct MascotBatch *batch = &gpu->batches[slot - 1];
            void *copy = batch->size == n ? batch->queue : realloc(batch->queue, n * sizeof(*queue));
            if (copy) {
                batch->queue = memcpy(copy, queue, n * sizeof(*queue));
                batch->size = n;
                batch->segments = count;
                batch->width_bit = views[0].width_bit;
                batch->len_mask = views[0].len_mask;
                memcpy(batch->clip, clip, sizeof(clip));
            } else slot = 0;
        }
        glBindBuffer(GL_ARRAY_BUFFER, gpu->buffer[slot]);
        glBufferData(GL_ARRAY_BUFFER,count*16*sizeof(nj_s4),gpu->segments,GL_STREAM_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER,0);
    }

    // The guest may mutate or replace a blob. Only retain matched bytes.
    // Single-texture HUD draws often alternate with a multi-texture scene.
    struct MascotAtlas *sheet = &gpu->atlases[textures > 1];
    if (!sheet->texture) glGenTextures(1, &sheet->texture);
    if (!sheet->texture) goto disable;
    int height = (bytes+1023)/1024, changed = height != sheet->height;
    if (changed) {
        nj_u1 *atlas = calloc(height,1024);
        if (!atlas) goto disable;
        free(sheet->pixels);
        sheet->pixels = atlas;
        sheet->height = height;
    }
    for (int i = 0; i < textures; ++i) {
        int size = 1024+views[i].len_mask+1;
        nj_u1 *slot = sheet->pixels + offsets[i]*4;
        if (!changed && !memcmp(slot,views[i].palette,size)) continue;
        memcpy(slot,views[i].palette,size);
        changed = 1;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D,sheet->texture);
    if (changed) {
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8UI,256,height,0,GL_RGBA_INTEGER,GL_UNSIGNED_BYTE,sheet->pixels);
    }
    if (glGetError() != GL_NO_ERROR) goto disable;
    if (!android_mascot_target(vm)) return 0;
    glUseProgram(gpu->program);
    glUniform2f(gpu->size_location,dst->width,dst->height);
    glBindTexture(GL_TEXTURE_2D,sheet->texture);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x1,y1,x2-x1,y2-y1);
    glBindVertexArray(gpu->vao[slot]);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP,0,4,count);
    glBindVertexArray(0);
    glDisable(GL_SCISSOR_TEST);
    if (glGetError() == GL_NO_ERROR) return 1;
disable:
    gpu->disabled = 1;
    return 0;
}
