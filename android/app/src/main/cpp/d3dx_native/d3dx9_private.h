/*
 * Copyright (C) 2002 Raphael Junqueira
 * Copyright (C) 2008 David Adam
 * Copyright (C) 2008 Tony Wasserka
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 *
 */

#ifndef __WINE_D3DX9_PRIVATE_H
#define __WINE_D3DX9_PRIVATE_H

#include <stdint.h>
#include "wine/debug.h"
#include "wine/rbtree.h"

#define COBJMACROS
#include "d3dx9.h"
#include "d3dx_helpers.h"

#define ULONG64_MAX (~(ULONG64)0)

#define FOURCC_TX_1 0x54580100

#define D3DX9_FILTER_INVALID_BITS 0xff80fff8
static inline HRESULT d3dx9_handle_load_filter(DWORD *filter)
{
    if (*filter == D3DX_DEFAULT)
        *filter = D3DX_FILTER_TRIANGLE | D3DX_FILTER_DITHER;

    return d3dx_validate_filter(*filter);
}

BOOL d3dximage_info_from_d3dx_image(D3DXIMAGE_INFO *info, struct d3dx_image *image);

struct d3dx_include_from_file
{
    ID3DXInclude ID3DXInclude_iface;
};

extern CRITICAL_SECTION from_file_mutex;
extern const struct ID3DXIncludeVtbl d3dx_include_from_file_vtbl;

HRESULT map_view_of_file(const WCHAR *filename, void **buffer, DWORD *length);
HRESULT load_resource_into_memory(HMODULE module, HRSRC resinfo, void **buffer, DWORD *length);

HRESULT write_buffer_to_file(const WCHAR *filename, ID3DXBuffer *buffer);

D3DFORMAT d3dformat_from_d3dx_pixel_format_id(enum d3dx_pixel_format_id format);
enum d3dx_pixel_format_id d3dx_pixel_format_id_from_d3dformat(D3DFORMAT format);
enum d3dx_resource_type d3dx_resource_type_from_d3dresourcetype(D3DRESOURCETYPE type);
enum d3dx_image_file_format d3dx_image_file_format_from_d3dximage_fileformat(D3DXIMAGE_FILEFORMAT iff);
D3DXIMAGE_FILEFORMAT d3dximage_fileformat_from_d3dx_image_file_format(enum d3dx_image_file_format iff);
const struct pixel_format_desc *get_d3dx_pixel_format_info(enum d3dx_pixel_format_id format);
const struct pixel_format_desc *get_format_info(D3DFORMAT format);
const struct pixel_format_desc *get_format_info_idx(int idx);
HRESULT d3dx9_save_pixels_to_memory(struct d3dx_pixels *src_pixels, const struct pixel_format_desc *src_fmt_desc,
        D3DXIMAGE_FILEFORMAT file_format, ID3DXBuffer **dst_buffer);

HRESULT lock_surface(IDirect3DSurface9 *surface, const RECT *surface_rect, D3DLOCKED_RECT *lock,
        IDirect3DSurface9 **temp_surface, BOOL write);
HRESULT unlock_surface(IDirect3DSurface9 *surface, const RECT *surface_rect,
        IDirect3DSurface9 *temp_surface, BOOL update);

/* debug helpers */
const char *debug_d3dxparameter_class(D3DXPARAMETER_CLASS c);
const char *debug_d3dxparameter_type(D3DXPARAMETER_TYPE t);
const char *debug_d3dxparameter_registerset(D3DXREGISTER_SET r);

/* parameter type conversion helpers */
static inline BOOL get_bool(D3DXPARAMETER_TYPE type, const void *data)
{
    switch (type)
    {
        case D3DXPT_FLOAT:
        case D3DXPT_INT:
        case D3DXPT_BOOL:
            return !!*(DWORD *)data;

        case D3DXPT_VOID:
            return *(BOOL *)data;

        default:
            return FALSE;
    }
}

static inline int get_int(D3DXPARAMETER_TYPE type, const void *data)
{
    switch (type)
    {
        case D3DXPT_FLOAT:
            return (int)(*(float *)data);

        case D3DXPT_INT:
        case D3DXPT_VOID:
            return *(int *)data;

        case D3DXPT_BOOL:
            return get_bool(type, data);

        default:
            return 0;
    }
}

static inline float get_float(D3DXPARAMETER_TYPE type, const void *data)
{
    switch (type)
    {
        case D3DXPT_FLOAT:
        case D3DXPT_VOID:
            return *(float *)data;

        case D3DXPT_INT:
            return (float)(*(int *)data);

        case D3DXPT_BOOL:
            return (float)get_bool(type, data);

        default:
            return 0.0f;
    }
}

static inline void set_number(void *outdata, D3DXPARAMETER_TYPE outtype, const void *indata, D3DXPARAMETER_TYPE intype)
{
    if (outtype == intype)
    {
        *(DWORD *)outdata = *(DWORD *)indata;
        return;
    }

    switch (outtype)
    {
        case D3DXPT_FLOAT:
            *(float *)outdata = get_float(intype, indata);
            break;

        case D3DXPT_BOOL:
            *(BOOL *)outdata = get_bool(intype, indata);
            break;

        case D3DXPT_INT:
            *(int *)outdata = get_int(intype, indata);
            break;

        default:
            *(DWORD *)outdata = 0;
            break;
    }
}

static inline BOOL is_param_type_sampler(D3DXPARAMETER_TYPE type)
{
    return type == D3DXPT_SAMPLER
            || type == D3DXPT_SAMPLER1D || type == D3DXPT_SAMPLER2D
            || type == D3DXPT_SAMPLER3D || type == D3DXPT_SAMPLERCUBE;
}

/* Returns the smallest power of 2 which is greater than or equal to num */
static inline uint32_t make_pow2(uint32_t num)
{
    DWORD index;

    return num && BitScanReverse(&index, num - 1) ? 1u << (index + 1) : 1;
}

struct d3dx_parameter;

enum pres_reg_tables
{
    PRES_REGTAB_IMMED,
    PRES_REGTAB_CONST,
    PRES_REGTAB_INPUT,
    PRES_REGTAB_OCONST,
    PRES_REGTAB_OBCONST,
    PRES_REGTAB_OICONST,
    PRES_REGTAB_TEMP,
    PRES_REGTAB_COUNT,
    PRES_REGTAB_FIRST_SHADER = PRES_REGTAB_CONST,
};

struct d3dx_const_param_eval_output
{
    struct d3dx_parameter *param;
    enum pres_reg_tables table;
    enum D3DXPARAMETER_CLASS constant_class;
    unsigned int register_index;
    unsigned int register_count;
    BOOL direct_copy;
    unsigned int element_count;
};

struct d3dx_const_tab
{
    unsigned int input_count;
    D3DXCONSTANT_DESC *inputs;
    struct d3dx_parameter **inputs_param;
    unsigned int const_set_count;
    unsigned int const_set_size;
    struct d3dx_const_param_eval_output *const_set;
    const enum pres_reg_tables *regset2table;
    ULONG64 update_version;
};

struct d3dx_regstore
{
    void *tables[PRES_REGTAB_COUNT];
    unsigned int table_sizes[PRES_REGTAB_COUNT]; /* registers count */
};

struct d3dx_pres_ins;

struct d3dx_preshader
{
    struct d3dx_regstore regs;

    unsigned int ins_count;
    struct d3dx_pres_ins *ins;

    struct d3dx_const_tab inputs;
};

struct d3dx_param_eval
{
    D3DXPARAMETER_TYPE param_type;

    struct d3dx_preshader pres;
    struct d3dx_const_tab shader_inputs;

    ULONG64 *version_counter;
};

struct param_rb_entry
{
    struct wine_rb_entry entry;
    char *full_name;
    struct d3dx_parameter *param;
};

struct d3dx_shared_data;
struct d3dx_top_level_parameter;

struct d3dx_parameter
{
    char magic_string[4];
    struct d3dx_top_level_parameter *top_level_param;
    struct d3dx_param_eval *param_eval;
    char *name;
    void *data;
    D3DXPARAMETER_CLASS class;
    D3DXPARAMETER_TYPE  type;
    unsigned int rows;
    unsigned int columns;
    unsigned int element_count;
    unsigned int member_count;
    uint32_t flags;
    unsigned int bytes;
    unsigned int object_id;

    struct d3dx_parameter *members;
    char *semantic;

    char *full_name;
    struct wine_rb_entry rb_entry;
};

struct d3dx_top_level_parameter
{
    struct d3dx_parameter param;
    unsigned int annotation_count;
    struct d3dx_parameter *annotations;
    ULONG64 update_version;
    ULONG64 *version_counter;
    struct d3dx_shared_data *shared_data;
};

struct d3dx_shared_data
{
    void *data;
    struct d3dx_top_level_parameter **parameters;
    unsigned int size, count;
    ULONG64 update_version;
};

struct d3dx_effect;

static inline BOOL is_top_level_parameter(struct d3dx_parameter *param)
{
    return &param->top_level_param->param == param;
}

static inline struct d3dx_top_level_parameter
        *top_level_parameter_from_parameter(struct d3dx_parameter *param)
{
    return CONTAINING_RECORD(param, struct d3dx_top_level_parameter, param);
}

static inline ULONG64 next_update_version(ULONG64 *version_counter)
{
    return ++*version_counter;
}

static inline BOOL is_top_level_param_dirty(struct d3dx_top_level_parameter *param, ULONG64 update_version)
{
    struct d3dx_shared_data *shared_data;

    if ((shared_data = param->shared_data))
        return update_version < shared_data->update_version;
    else
        return update_version < param->update_version;
}

static inline BOOL is_param_dirty(struct d3dx_parameter *param, ULONG64 update_version)
{
    return is_top_level_param_dirty(param->top_level_param, update_version);
}

struct d3dx_parameters_store
{
    struct wine_rb_tree tree;
    struct d3dx_top_level_parameter *parameters;
    unsigned int count;

    char *full_name_tmp;
    unsigned int full_name_tmp_size;
};

extern const unsigned int d3dx_decltype_size[];

HRESULT d3dx_init_parameters_store(struct d3dx_parameters_store *store, unsigned int count);
void d3dx_parameters_store_cleanup(struct d3dx_parameters_store *store);
struct d3dx_parameter *get_parameter_by_name(struct d3dx_parameters_store *store,
        struct d3dx_parameter *parameter, const char *name);

#ifdef D3DX_NATIVE
/* Cost breakdown of the native effects for the bridge profile (guest_runtime.cpp,
 * flag /sdcard/nfsu2/bridge_profile): device calls made by the effects (all, and
 * the shader-constant uploads among them), preshader runs and instructions, and
 * the time spent in set_constants (gathering dirty parameters into registers,
 * device uploads included). Plain counters: effects run on the guest thread only. */
struct d3dx_native_profile
{
    int enabled;
    unsigned long long device_calls, device_ns;
    unsigned long long constant_calls, constant_ns;
    unsigned long long preshader_runs, preshader_ns, preshader_instructions;
    unsigned long long set_constants_calls, set_constants_ns;
    /* CommitChanges: calls, calls with no device call and no preshader run,
     * pass states visited, const-table inputs scanned for dirtiness, constant
     * sets scanned in set_constants. */
    unsigned long long commits, empty_commits, states_visited, inputs_scanned, consts_scanned;
};
extern struct d3dx_native_profile d3dx_native_profile;
unsigned long long d3dx_native_now_ns(void);
#ifdef NFS_DIAGNOSTICS
/* The redundant-state counter (guest_runtime.cpp, d3d_repeats): every state call the effects make. */
void nfs_d3dx_note_SetRenderState(unsigned long state, unsigned long value);
void nfs_d3dx_note_SetFVF(unsigned long fvf);
void nfs_d3dx_note_SetTexture(unsigned long unit, const void *texture);
void nfs_d3dx_note_SetTextureStageState(unsigned long stage, unsigned long type, unsigned long value);
void nfs_d3dx_note_SetSamplerState(unsigned long sampler, unsigned long type, unsigned long value);
void nfs_d3dx_note_SetVertexShader(const void *shader);
void nfs_d3dx_note_SetPixelShader(const void *shader);
void nfs_d3dx_note_SetTransform(unsigned long state, const void *matrix);
void nfs_d3dx_note_LightEnable(unsigned long index, int enable);
void nfs_d3dx_note_SetLight(unsigned long index, const void *light);
void nfs_d3dx_note_SetMaterial(const void *material);
void nfs_d3dx_note_SetNPatchMode(float segments);
void nfs_d3dx_note_SetVertexShaderConstantF(unsigned start, const void *data, unsigned count);
void nfs_d3dx_note_SetVertexShaderConstantI(unsigned start, const void *data, unsigned count);
void nfs_d3dx_note_SetVertexShaderConstantB(unsigned start, const void *data, unsigned count);
void nfs_d3dx_note_SetPixelShaderConstantF(unsigned start, const void *data, unsigned count);
void nfs_d3dx_note_SetPixelShaderConstantI(unsigned start, const void *data, unsigned count);
void nfs_d3dx_note_SetPixelShaderConstantB(unsigned start, const void *data, unsigned count);
/* With a state manager the calls go to the game's object, which reaches the device through the bridge. */
#define D3DX_NOTE_STATE(manager, method, ...) do { if (!(manager)) nfs_d3dx_note_##method(__VA_ARGS__); } while (0)
#else
#define D3DX_NOTE_STATE(manager, method, ...) ((void)0)
#endif
/* The redundant-state filter (d3d9_bridge.cpp, state_shadow): nonzero when the device already holds the
 * value, so the call is skipped; a failed call invalidates the shadow. With a state manager the calls go
 * to the game's object, which reaches the device through the bridge and its filter. */
void nfs_shadow_invalidate(void);
void nfs_shadow_recording(int on);
int nfs_shadow_render_state(unsigned long state, unsigned long value);
int nfs_shadow_sampler_state(unsigned long sampler, unsigned long type, unsigned long value);
int nfs_shadow_stage_state(unsigned long stage, unsigned long type, unsigned long value);
int nfs_shadow_texture(unsigned long stage, const void *texture);
int nfs_shadow_vertex_shader(const void *shader);
int nfs_shadow_pixel_shader(const void *shader);
#define D3DX_SKIP_SetRenderState(...) nfs_shadow_render_state(__VA_ARGS__)
#define D3DX_SKIP_SetSamplerState(...) nfs_shadow_sampler_state(__VA_ARGS__)
#define D3DX_SKIP_SetTextureStageState(...) nfs_shadow_stage_state(__VA_ARGS__)
#define D3DX_SKIP_SetTexture(...) nfs_shadow_texture(__VA_ARGS__)
#define D3DX_SKIP_SetVertexShader(...) nfs_shadow_vertex_shader(__VA_ARGS__)
#define D3DX_SKIP_SetPixelShader(...) nfs_shadow_pixel_shader(__VA_ARGS__)
#define D3DX_SKIP_SetFVF(...) 0
#define D3DX_SKIP_SetTransform(...) 0
#define D3DX_SKIP_LightEnable(...) 0
#define D3DX_SKIP_SetLight(...) 0
#define D3DX_SKIP_SetMaterial(...) 0
#define D3DX_SKIP_SetNPatchMode(...) 0
#define D3DX_SKIP_SetVertexShaderConstantF(...) 0
#define D3DX_SKIP_SetVertexShaderConstantI(...) 0
#define D3DX_SKIP_SetVertexShaderConstantB(...) 0
#define D3DX_SKIP_SetPixelShaderConstantF(...) 0
#define D3DX_SKIP_SetPixelShaderConstantI(...) 0
#define D3DX_SKIP_SetPixelShaderConstantB(...) 0
#define SET_D3D_STATE_(manager, device, method, ...) ({ \
        D3DX_NOTE_STATE(manager, method, __VA_ARGS__); \
        HRESULT _profile_hr = D3D_OK; \
        if (manager || !D3DX_SKIP_##method(__VA_ARGS__)) \
        { \
            unsigned long long _profile_start = d3dx_native_profile.enabled ? d3dx_native_now_ns() : 0; \
            _profile_hr = manager ? manager->lpVtbl->method(manager, __VA_ARGS__) \
                    : device->lpVtbl->method(device, __VA_ARGS__); \
            if (FAILED(_profile_hr) && !manager) nfs_shadow_invalidate(); \
            if (_profile_start) { d3dx_native_profile.device_ns += d3dx_native_now_ns() - _profile_start; \
                    ++d3dx_native_profile.device_calls; } \
        } \
        _profile_hr; })
#else
#define SET_D3D_STATE_(manager, device, method, ...) (manager ? manager->lpVtbl->method(manager, __VA_ARGS__) \
        : device->lpVtbl->method(device, __VA_ARGS__))
#endif
#define SET_D3D_STATE(base_effect, ...) SET_D3D_STATE_(base_effect->manager, base_effect->device, __VA_ARGS__)

HRESULT d3dx_create_param_eval(struct d3dx_parameters_store *parameters, void *byte_code,
        unsigned int byte_code_size, D3DXPARAMETER_TYPE type,
        struct d3dx_param_eval **peval, ULONG64 *version_counter,
        const char **skip_constants, unsigned int skip_constants_count);
void d3dx_free_param_eval(struct d3dx_param_eval *peval);
HRESULT d3dx_evaluate_parameter(struct d3dx_param_eval *peval,
        const struct d3dx_parameter *param, void *param_value);
HRESULT d3dx_param_eval_set_shader_constants(ID3DXEffectStateManager *manager, struct IDirect3DDevice9 *device,
        struct d3dx_param_eval *peval, BOOL update_all);
BOOL is_param_eval_input_dirty(struct d3dx_param_eval *peval, ULONG64 update_version);

struct ctab_constant {
    D3DXCONSTANT_DESC desc;
    WORD constantinfo_reserved;
    struct ctab_constant *constants;
};

const struct ctab_constant *d3dx_shader_get_ctab_constant(ID3DXConstantTable *iface,
        D3DXHANDLE constant);

#endif /* __WINE_D3DX9_PRIVATE_H */
