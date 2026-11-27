/* DirectDraw 7 / Direct3D 7 types, constants, GUIDs and COM vtables, as the
 * DirectX 7 SDK (ddraw.h, d3d.h, d3dtypes.h, d3dcaps.h) defines them for
 * 32-bit Windows. Only what ddraw.dll needs; layouts are checked against the
 * SDK sizes and against the vtable offsets Rune's D3DDrv.dll calls (see the
 * spec at the top of src/ddraw.c). */
#pragma once

#include "win32.h"

/* ---- HRESULTs ---- */
#define MAKE_DDHRESULT(code) ((HRESULT)(0x88760000u | (code)))
#define DD_OK                           S_OK
#define D3D_OK                          S_OK
#define DDERR_GENERIC                   E_FAIL
#define DDERR_UNSUPPORTED               E_NOTIMPL
#define DDERR_INVALIDPARAMS             E_INVALIDARG
#define DDERR_OUTOFMEMORY               E_OUTOFMEMORY
#define CLASS_E_NOAGGREGATION_DD        ((HRESULT)0x80040110)
#define DDERR_ALREADYINITIALIZED        MAKE_DDHRESULT(5)
#define DDERR_CANNOTATTACHSURFACE       MAKE_DDHRESULT(10)
#define DDERR_CANNOTDETACHSURFACE       MAKE_DDHRESULT(20)
#define DDERR_INVALIDCAPS               MAKE_DDHRESULT(100)
#define DDERR_INVALIDMODE               MAKE_DDHRESULT(120)
#define DDERR_INVALIDOBJECT             MAKE_DDHRESULT(130)
#define DDERR_INVALIDPIXELFORMAT        MAKE_DDHRESULT(145)
#define DDERR_INVALIDRECT               MAKE_DDHRESULT(150)
#define DDERR_NOTFOUND                  MAKE_DDHRESULT(255)
#define DDERR_NOZBUFFERHW               MAKE_DDHRESULT(340)
#define DDERR_OUTOFVIDEOMEMORY          MAKE_DDHRESULT(380)
#define DDERR_COLORKEYNOTSET            MAKE_DDHRESULT(400)
#define DDERR_SURFACEALREADYATTACHED    MAKE_DDHRESULT(410)
#define DDERR_SURFACEBUSY               MAKE_DDHRESULT(430)
#define DDERR_SURFACELOST               MAKE_DDHRESULT(450)
#define DDERR_SURFACENOTATTACHED        MAKE_DDHRESULT(460)
#define DDERR_TOOBIGSIZE                MAKE_DDHRESULT(480)
#define DDERR_UNSUPPORTEDFORMAT         MAKE_DDHRESULT(510)
#define DDERR_NOCLIPPERATTACHED         MAKE_DDHRESULT(568)
#define DDERR_NOHWND                    MAKE_DDHRESULT(569)
#define DDERR_NOPALETTEATTACHED         MAKE_DDHRESULT(572)
#define DDERR_NOTFLIPPABLE              MAKE_DDHRESULT(582)
#define DDERR_NOTLOCKED                 MAKE_DDHRESULT(584)
#define DDERR_CANTCREATEDC              MAKE_DDHRESULT(585)
#define DDERR_NOEXCLUSIVEMODE           MAKE_DDHRESULT(225)
#define DDERR_EXCLUSIVEMODEALREADYSET   MAKE_DDHRESULT(581)
#define D3DERR_SCENE_IN_SCENE           MAKE_DDHRESULT(890)
#define D3DERR_SCENE_NOT_IN_SCENE       MAKE_DDHRESULT(891)
#define D3DERR_INVALIDVERTEXFORMAT      MAKE_DDHRESULT(2048)
#define D3DERR_VERTEXBUFFEROPTIMIZED    MAKE_DDHRESULT(2060)
#define D3DERR_VERTEXBUFFERLOCKED       MAKE_DDHRESULT(2062)
#define D3DERR_VERTEXBUFFERUNLOCKFAILED MAKE_DDHRESULT(2063)
#define D3DERR_ZBUFFER_NOTPRESENT       MAKE_DDHRESULT(2070)
#define D3DERR_UNSUPPORTEDCOLOROPERATION MAKE_DDHRESULT(2073)
#define D3DERR_UNSUPPORTEDALPHAOPERATION MAKE_DDHRESULT(2075)

#define DDENUMRET_CANCEL 0
#define DDENUMRET_OK     1
#define D3DENUMRET_CANCEL 0
#define D3DENUMRET_OK     1

/* ---- Basic structures ---- */
typedef struct { DWORD dwColorSpaceLowValue, dwColorSpaceHighValue; } DDCOLORKEY;

typedef struct {
    DWORD dwSize;
    DWORD dwFlags;
    DWORD dwFourCC;
    union { DWORD dwRGBBitCount, dwYUVBitCount, dwZBufferBitDepth, dwAlphaBitDepth,
            dwLuminanceBitCount, dwBumpBitCount; };
    union { DWORD dwRBitMask, dwYBitMask, dwStencilBitDepth, dwLuminanceBitMask,
            dwBumpDuBitMask; };
    union { DWORD dwGBitMask, dwUBitMask, dwZBitMask, dwBumpDvBitMask; };
    union { DWORD dwBBitMask, dwVBitMask, dwStencilBitMask, dwBumpLuminanceBitMask; };
    union { DWORD dwRGBAlphaBitMask, dwYUVAlphaBitMask, dwLuminanceAlphaBitMask,
            dwRGBZBitMask, dwYUVZBitMask; };
} DDPIXELFORMAT;

typedef struct { DWORD dwCaps; } DDSCAPS;
typedef struct { DWORD dwCaps, dwCaps2, dwCaps3, dwCaps4; } DDSCAPS2;

typedef struct {
    DWORD dwSize;                 /* 0x00 */
    DWORD dwFlags;                /* 0x04 */
    DWORD dwHeight;               /* 0x08 */
    DWORD dwWidth;                /* 0x0c */
    union { LONG lPitch; DWORD dwLinearSize; };          /* 0x10 */
    union { DWORD dwBackBufferCount; DWORD dwDepth; };   /* 0x14 */
    union { DWORD dwMipMapCount, dwRefreshRate, dwSrcVBHandle; }; /* 0x18 */
    DWORD dwAlphaBitDepth;        /* 0x1c */
    DWORD dwReserved;             /* 0x20 */
    LPVOID lpSurface;             /* 0x24 */
    union { DDCOLORKEY ddckCKDestOverlay; DWORD dwEmptyFaceColor; }; /* 0x28 */
    DDCOLORKEY ddckCKDestBlt;     /* 0x30 */
    DDCOLORKEY ddckCKSrcOverlay;  /* 0x38 */
    DDCOLORKEY ddckCKSrcBlt;      /* 0x40 */
    union { DDPIXELFORMAT ddpfPixelFormat; DWORD dwFVF; }; /* 0x48 */
    DDSCAPS2 ddsCaps;             /* 0x68 */
    DWORD dwTextureStage;         /* 0x78 */
} DDSURFACEDESC2;

/* The DirectDraw 1-3 surface description (IDirectDraw::EnumDisplayModes). */
typedef struct {
    DWORD dwSize, dwFlags, dwHeight, dwWidth;
    union { LONG lPitch; DWORD dwLinearSize; };
    DWORD dwBackBufferCount;
    union { DWORD dwMipMapCount, dwZBufferBitDepth, dwRefreshRate; };
    DWORD dwAlphaBitDepth, dwReserved;
    LPVOID lpSurface;
    DDCOLORKEY ddckCKDestOverlay, ddckCKDestBlt, ddckCKSrcOverlay, ddckCKSrcBlt;
    DDPIXELFORMAT ddpfPixelFormat;
    DDSCAPS ddsCaps;
} DDSURFACEDESC;

#define DD_ROP_SPACE 8
typedef struct {
    DWORD dwSize;                         /* 0x000 */
    DWORD dwCaps;                         /* 0x004 */
    DWORD dwCaps2;                        /* 0x008 */
    DWORD dwCKeyCaps, dwFXCaps, dwFXAlphaCaps, dwPalCaps, dwSVCaps;
    DWORD dwAlphaBltConstBitDepths, dwAlphaBltPixelBitDepths, dwAlphaBltSurfaceBitDepths;
    DWORD dwAlphaOverlayConstBitDepths, dwAlphaOverlayPixelBitDepths, dwAlphaOverlaySurfaceBitDepths;
    DWORD dwZBufferBitDepths;             /* 0x038 */
    DWORD dwVidMemTotal;                  /* 0x03c */
    DWORD dwVidMemFree;                   /* 0x040 */
    DWORD dwMaxVisibleOverlays, dwCurrVisibleOverlays, dwNumFourCCCodes;
    DWORD dwAlignBoundarySrc, dwAlignSizeSrc, dwAlignBoundaryDest, dwAlignSizeDest, dwAlignStrideAlign;
    DWORD dwRops[DD_ROP_SPACE];
    DDSCAPS ddsOldCaps;
    DWORD dwMinOverlayStretch, dwMaxOverlayStretch, dwMinLiveVideoStretch, dwMaxLiveVideoStretch;
    DWORD dwMinHwCodecStretch, dwMaxHwCodecStretch, dwReserved1, dwReserved2, dwReserved3;
    DWORD dwSVBCaps, dwSVBCKeyCaps, dwSVBFXCaps, dwSVBRops[DD_ROP_SPACE];
    DWORD dwVSBCaps, dwVSBCKeyCaps, dwVSBFXCaps, dwVSBRops[DD_ROP_SPACE];
    DWORD dwSSBCaps, dwSSBCKeyCaps, dwSSBFXCaps, dwSSBRops[DD_ROP_SPACE];
    DWORD dwMaxVideoPorts, dwCurrVideoPorts, dwSVBCaps2;
    DWORD dwNLVBCaps, dwNLVBCaps2, dwNLVBCKeyCaps, dwNLVBFXCaps, dwNLVBRops[DD_ROP_SPACE];
    DDSCAPS2 ddsCaps;                     /* 0x16c */
} DDCAPS;

#define MAX_DDDEVICEID_STRING 512
typedef struct {
    char szDriver[MAX_DDDEVICEID_STRING];
    char szDescription[MAX_DDDEVICEID_STRING];
    /* A LARGE_INTEGER in ddraw.h; DWORDs here because the game embeds the
     * structure with 4-byte packing (UE1 headers use pack(4)): it reserves
     * 0x42c bytes, so we must not write the 8-byte-alignment tail. */
    struct { DWORD LowPart; LONG HighPart; } liDriverVersion;   /* 0x400 */
    DWORD dwVendorId, dwDeviceId, dwSubSysId, dwRevision;
    GUID guidDeviceIdentifier;
    DWORD dwWHQLLevel;
} DDDEVICEIDENTIFIER2;

typedef struct { WORD red[256], green[256], blue[256]; } DDGAMMARAMP;

typedef struct {
    DWORD dwSize, dwDDFX, dwROP, dwDDROP, dwRotationAngle, dwZBufferOpCode;
    DWORD dwZBufferLow, dwZBufferHigh, dwZBufferBaseDest, dwZDestConstBitDepth;
    union { DWORD dwZDestConst; void *lpDDSZBufferDest; };
    DWORD dwZSrcConstBitDepth;
    union { DWORD dwZSrcConst; void *lpDDSZBufferSrc; };
    DWORD dwAlphaEdgeBlendBitDepth, dwAlphaEdgeBlend, dwReserved, dwAlphaDestConstBitDepth;
    union { DWORD dwAlphaDestConst; void *lpDDSAlphaDest; };
    DWORD dwAlphaSrcConstBitDepth;
    union { DWORD dwAlphaSrcConst; void *lpDDSAlphaSrc; };
    union { DWORD dwFillColor, dwFillDepth, dwFillPixel; void *lpDDSPattern; };  /* 0x50 */
    DDCOLORKEY ddckDestColorkey, ddckSrcColorkey;
} DDBLTFX;

typedef struct { BYTE peRed, peGreen, peBlue, peFlags; } PALETTEENTRY;

/* ---- DirectDraw flags ---- */
#define DDSD_CAPS            0x00000001
#define DDSD_HEIGHT          0x00000002
#define DDSD_WIDTH           0x00000004
#define DDSD_PITCH           0x00000008
#define DDSD_BACKBUFFERCOUNT 0x00000020
#define DDSD_ZBUFFERBITDEPTH 0x00000040
#define DDSD_LPSURFACE       0x00000800
#define DDSD_PIXELFORMAT     0x00001000
#define DDSD_CKSRCBLT        0x00010000
#define DDSD_MIPMAPCOUNT     0x00020000
#define DDSD_REFRESHRATE     0x00040000
#define DDSD_LINEARSIZE      0x00080000
#define DDSD_TEXTURESTAGE    0x00100000

#define DDSCAPS_ALPHA          0x00000002
#define DDSCAPS_BACKBUFFER     0x00000004
#define DDSCAPS_COMPLEX        0x00000008
#define DDSCAPS_FLIP           0x00000010
#define DDSCAPS_FRONTBUFFER    0x00000020
#define DDSCAPS_OFFSCREENPLAIN 0x00000040
#define DDSCAPS_PALETTE        0x00000100
#define DDSCAPS_PRIMARYSURFACE 0x00000200
#define DDSCAPS_SYSTEMMEMORY   0x00000800
#define DDSCAPS_TEXTURE        0x00001000
#define DDSCAPS_3DDEVICE       0x00002000
#define DDSCAPS_VIDEOMEMORY    0x00004000
#define DDSCAPS_VISIBLE        0x00008000
#define DDSCAPS_WRITEONLY      0x00010000
#define DDSCAPS_ZBUFFER        0x00020000
#define DDSCAPS_MIPMAP         0x00400000
#define DDSCAPS_LOCALVIDMEM    0x10000000
#define DDSCAPS_NONLOCALVIDMEM 0x20000000

#define DDSCAPS2_HINTDYNAMIC      0x00000004
#define DDSCAPS2_HINTSTATIC       0x00000008
#define DDSCAPS2_TEXTUREMANAGE    0x00000010
#define DDSCAPS2_MIPMAPSUBLEVEL   0x00010000
#define DDSCAPS2_D3DTEXTUREMANAGE 0x00020000

#define DDPF_ALPHAPIXELS     0x00000001
#define DDPF_ALPHA           0x00000002
#define DDPF_FOURCC          0x00000004
#define DDPF_PALETTEINDEXED8 0x00000020
#define DDPF_RGB             0x00000040
#define DDPF_ZBUFFER         0x00000400
#define DDPF_STENCILBUFFER   0x00004000
#define DDPF_LUMINANCE       0x00020000

#define DDSCL_FULLSCREEN  0x00000001
#define DDSCL_ALLOWREBOOT 0x00000002
#define DDSCL_NORMAL      0x00000008
#define DDSCL_EXCLUSIVE   0x00000010
#define DDSCL_FPUSETUP    0x00000800

#define DDLOCK_WAIT            0x00000001
#define DDLOCK_READONLY        0x00000010
#define DDLOCK_WRITEONLY       0x00000020
#define DDLOCK_NOSYSLOCK       0x00000800
#define DDLOCK_NOOVERWRITE     0x00001000
#define DDLOCK_DISCARDCONTENTS 0x00002000
#define DDLOCK_DONOTWAIT       0x00004000

#define DDBLT_ASYNC     0x00000200
#define DDBLT_COLORFILL 0x00000400
#define DDBLT_DDFX      0x00000800
#define DDBLT_KEYSRC    0x00008000
#define DDBLT_WAIT      0x01000000
#define DDBLT_DEPTHFILL 0x02000000

#define DDBLTFAST_SRCCOLORKEY 0x00000001

#define DDFLIP_WAIT    0x00000001
#define DDFLIP_NOVSYNC 0x00000008

#define DDCKEY_SRCBLT 0x00000008

/* DDCAPS */
#define DDCAPS_3D             0x00000001
#define DDCAPS_BLT            0x00000040
#define DDCAPS_BLTCOLORFILL   0x04000000
#define DDCAPS_BLTDEPTHFILL   0x10000000
#define DDCAPS_BLTSTRETCH     0x00000200
#define DDCAPS_COLORKEY       0x00400000
#define DDCAPS_GDI            0x00000080
#define DDCAPS_ZBLTS          0x00800000
#define DDCAPS_CANBLTSYSMEM   0x80000000
#define DDCAPS2_NOPAGELOCKREQUIRED 0x00000800
#define DDCAPS2_WIDESURFACES       0x00001000
#define DDCAPS2_PRIMARYGAMMA       0x00020000
#define DDCAPS2_CANRENDERWINDOWED  0x00080000
#define DDCAPS2_FLIPNOVSYNC        0x08000000
#define DDBD_8  0x00000800
#define DDBD_16 0x00000400
#define DDBD_24 0x00000200
#define DDBD_32 0x00000100

#define DDENUM_ATTACHEDSECONDARYDEVICES 0x00000001

/* ---- Direct3D 7 ---- */
typedef float D3DVALUE;
typedef DWORD D3DCOLOR;
typedef struct { LONG x1, y1, x2, y2; } D3DRECT;
typedef struct { D3DVALUE x, y, z; } D3DVECTOR;
typedef struct { D3DVALUE r, g, b, a; } D3DCOLORVALUE;
typedef struct { D3DVALUE m[4][4]; } D3DMATRIX;   /* _11.._44, row major */

typedef struct {
    DWORD dwX, dwY, dwWidth, dwHeight;
    D3DVALUE dvMinZ, dvMaxZ;
} D3DVIEWPORT7;

typedef struct {
    D3DCOLORVALUE diffuse, ambient, specular, emissive;
    D3DVALUE power;
} D3DMATERIAL7;

typedef struct {
    DWORD dltType;
    D3DCOLORVALUE dcvDiffuse, dcvSpecular, dcvAmbient;
    D3DVECTOR dvPosition, dvDirection;
    D3DVALUE dvRange, dvFalloff, dvAttenuation0, dvAttenuation1, dvAttenuation2, dvTheta, dvPhi;
} D3DLIGHT7;

typedef struct {
    DWORD dwFlags, dwStatus;
    float minx, maxx, miny, maxy, minz, maxz;
} D3DCLIPSTATUS;

typedef struct {
    DWORD dwSize, dwCaps, dwFVF, dwNumVertices;
} D3DVERTEXBUFFERDESC;

typedef struct { LPVOID lpvData; DWORD dwStride; } D3DDP_PTRSTRIDE;
#define D3DDP_MAXTEXCOORD 8
typedef struct {
    D3DDP_PTRSTRIDE position, normal, diffuse, specular;
    D3DDP_PTRSTRIDE textureCoords[D3DDP_MAXTEXCOORD];
} D3DDRAWPRIMITIVESTRIDEDDATA;

typedef struct {
    DWORD dwSize, dwMiscCaps, dwRasterCaps, dwZCmpCaps, dwSrcBlendCaps, dwDestBlendCaps;
    DWORD dwAlphaCmpCaps, dwShadeCaps, dwTextureCaps, dwTextureFilterCaps;
    DWORD dwTextureBlendCaps, dwTextureAddressCaps, dwStippleWidth, dwStippleHeight;
} D3DPRIMCAPS;

typedef struct {
    DWORD dwDevCaps;                      /* 0x00 */
    D3DPRIMCAPS dpcLineCaps;              /* 0x04 */
    D3DPRIMCAPS dpcTriCaps;               /* 0x3c */
    DWORD dwDeviceRenderBitDepth;         /* 0x74 */
    DWORD dwDeviceZBufferBitDepth;        /* 0x78 */
    DWORD dwMinTextureWidth, dwMinTextureHeight;   /* 0x7c */
    DWORD dwMaxTextureWidth, dwMaxTextureHeight;   /* 0x84 */
    DWORD dwMaxTextureRepeat, dwMaxTextureAspectRatio, dwMaxAnisotropy; /* 0x8c */
    D3DVALUE dvGuardBandLeft, dvGuardBandTop, dvGuardBandRight, dvGuardBandBottom; /* 0x98 */
    D3DVALUE dvExtentsAdjust;             /* 0xa8 */
    DWORD dwStencilCaps;                  /* 0xac */
    DWORD dwFVFCaps;                      /* 0xb0 */
    DWORD dwTextureOpCaps;                /* 0xb4 */
    WORD wMaxTextureBlendStages;          /* 0xb8 */
    WORD wMaxSimultaneousTextures;        /* 0xba */
    DWORD dwMaxActiveLights;              /* 0xbc */
    D3DVALUE dvMaxVertexW;                /* 0xc0 */
    GUID deviceGUID;                      /* 0xc4 */
    WORD wMaxUserClipPlanes, wMaxVertexBlendMatrices; /* 0xd4 */
    DWORD dwVertexProcessingCaps;         /* 0xd8 */
    DWORD dwReserved1, dwReserved2, dwReserved3, dwReserved4;
} D3DDEVICEDESC7;

/* D3DPRIMITIVETYPE */
enum { D3DPT_POINTLIST = 1, D3DPT_LINELIST, D3DPT_LINESTRIP, D3DPT_TRIANGLELIST,
       D3DPT_TRIANGLESTRIP, D3DPT_TRIANGLEFAN };

/* D3DTRANSFORMSTATETYPE */
enum { D3DTRANSFORMSTATE_WORLD = 1, D3DTRANSFORMSTATE_VIEW = 2, D3DTRANSFORMSTATE_PROJECTION = 3,
       D3DTRANSFORMSTATE_WORLD1 = 4, D3DTRANSFORMSTATE_WORLD2 = 5, D3DTRANSFORMSTATE_WORLD3 = 6,
       D3DTRANSFORMSTATE_TEXTURE0 = 16, D3DTRANSFORMSTATE_TEXTURE7 = 23 };

/* D3DRENDERSTATETYPE */
enum {
    D3DRENDERSTATE_ANTIALIAS = 2, D3DRENDERSTATE_TEXTUREADDRESS = 3,
    D3DRENDERSTATE_TEXTUREPERSPECTIVE = 4, D3DRENDERSTATE_WRAPU = 5, D3DRENDERSTATE_WRAPV = 6,
    D3DRENDERSTATE_ZENABLE = 7, D3DRENDERSTATE_FILLMODE = 8, D3DRENDERSTATE_SHADEMODE = 9,
    D3DRENDERSTATE_LINEPATTERN = 10, D3DRENDERSTATE_ZWRITEENABLE = 14,
    D3DRENDERSTATE_ALPHATESTENABLE = 15, D3DRENDERSTATE_LASTPIXEL = 16,
    D3DRENDERSTATE_TEXTUREMAG = 17, D3DRENDERSTATE_TEXTUREMIN = 18,
    D3DRENDERSTATE_SRCBLEND = 19, D3DRENDERSTATE_DESTBLEND = 20,
    D3DRENDERSTATE_TEXTUREMAPBLEND = 21, D3DRENDERSTATE_CULLMODE = 22,
    D3DRENDERSTATE_ZFUNC = 23, D3DRENDERSTATE_ALPHAREF = 24, D3DRENDERSTATE_ALPHAFUNC = 25,
    D3DRENDERSTATE_DITHERENABLE = 26, D3DRENDERSTATE_ALPHABLENDENABLE = 27,
    D3DRENDERSTATE_FOGENABLE = 28, D3DRENDERSTATE_SPECULARENABLE = 29,
    D3DRENDERSTATE_ZVISIBLE = 30, D3DRENDERSTATE_STIPPLEDALPHA = 33,
    D3DRENDERSTATE_FOGCOLOR = 34, D3DRENDERSTATE_FOGTABLEMODE = 35,
    D3DRENDERSTATE_FOGSTART = 36, D3DRENDERSTATE_FOGEND = 37, D3DRENDERSTATE_FOGDENSITY = 38,
    D3DRENDERSTATE_EDGEANTIALIAS = 40, D3DRENDERSTATE_COLORKEYENABLE = 41,
    D3DRENDERSTATE_BORDERCOLOR = 43, D3DRENDERSTATE_TEXTUREADDRESSU = 44,
    D3DRENDERSTATE_TEXTUREADDRESSV = 45, D3DRENDERSTATE_MIPMAPLODBIAS = 46,
    D3DRENDERSTATE_ZBIAS = 47, D3DRENDERSTATE_RANGEFOGENABLE = 48,
    D3DRENDERSTATE_ANISOTROPY = 49, D3DRENDERSTATE_FLUSHBATCH = 50,
    D3DRENDERSTATE_STENCILENABLE = 52, D3DRENDERSTATE_STENCILFAIL = 53,
    D3DRENDERSTATE_STENCILZFAIL = 54, D3DRENDERSTATE_STENCILPASS = 55,
    D3DRENDERSTATE_STENCILFUNC = 56, D3DRENDERSTATE_STENCILREF = 57,
    D3DRENDERSTATE_STENCILMASK = 58, D3DRENDERSTATE_STENCILWRITEMASK = 59,
    D3DRENDERSTATE_TEXTUREFACTOR = 60, D3DRENDERSTATE_WRAP0 = 128, D3DRENDERSTATE_WRAP7 = 135,
    D3DRENDERSTATE_CLIPPING = 136, D3DRENDERSTATE_LIGHTING = 137, D3DRENDERSTATE_EXTENTS = 138,
    D3DRENDERSTATE_AMBIENT = 139, D3DRENDERSTATE_FOGVERTEXMODE = 140,
    D3DRENDERSTATE_COLORVERTEX = 141, D3DRENDERSTATE_LOCALVIEWER = 142,
    D3DRENDERSTATE_NORMALIZENORMALS = 143, D3DRENDERSTATE_COLORKEYBLENDENABLE = 144,
    D3DRENDERSTATE_DIFFUSEMATERIALSOURCE = 145, D3DRENDERSTATE_SPECULARMATERIALSOURCE = 146,
    D3DRENDERSTATE_AMBIENTMATERIALSOURCE = 147, D3DRENDERSTATE_EMISSIVEMATERIALSOURCE = 148,
    D3DRENDERSTATE_VERTEXBLEND = 151, D3DRENDERSTATE_CLIPPLANEENABLE = 152,
};
#define D3D_MAXRENDERSTATES 256

enum { D3DZB_FALSE = 0, D3DZB_TRUE = 1, D3DZB_USEW = 2 };
enum { D3DFILL_POINT = 1, D3DFILL_WIREFRAME = 2, D3DFILL_SOLID = 3 };
enum { D3DSHADE_FLAT = 1, D3DSHADE_GOURAUD = 2, D3DSHADE_PHONG = 3 };
enum { D3DBLEND_ZERO = 1, D3DBLEND_ONE, D3DBLEND_SRCCOLOR, D3DBLEND_INVSRCCOLOR,
       D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, D3DBLEND_DESTALPHA, D3DBLEND_INVDESTALPHA,
       D3DBLEND_DESTCOLOR, D3DBLEND_INVDESTCOLOR, D3DBLEND_SRCALPHASAT,
       D3DBLEND_BOTHSRCALPHA, D3DBLEND_BOTHINVSRCALPHA };
enum { D3DCULL_NONE = 1, D3DCULL_CW = 2, D3DCULL_CCW = 3 };
enum { D3DCMP_NEVER = 1, D3DCMP_LESS, D3DCMP_EQUAL, D3DCMP_LESSEQUAL, D3DCMP_GREATER,
       D3DCMP_NOTEQUAL, D3DCMP_GREATEREQUAL, D3DCMP_ALWAYS };
enum { D3DFOG_NONE = 0, D3DFOG_EXP = 1, D3DFOG_EXP2 = 2, D3DFOG_LINEAR = 3 };

/* D3DTEXTURESTAGESTATETYPE */
enum {
    D3DTSS_COLOROP = 1, D3DTSS_COLORARG1 = 2, D3DTSS_COLORARG2 = 3, D3DTSS_ALPHAOP = 4,
    D3DTSS_ALPHAARG1 = 5, D3DTSS_ALPHAARG2 = 6, D3DTSS_BUMPENVMAT00 = 7, D3DTSS_BUMPENVMAT01 = 8,
    D3DTSS_BUMPENVMAT10 = 9, D3DTSS_BUMPENVMAT11 = 10, D3DTSS_TEXCOORDINDEX = 11,
    D3DTSS_ADDRESS = 12, D3DTSS_ADDRESSU = 13, D3DTSS_ADDRESSV = 14, D3DTSS_BORDERCOLOR = 15,
    D3DTSS_MAGFILTER = 16, D3DTSS_MINFILTER = 17, D3DTSS_MIPFILTER = 18,
    D3DTSS_MIPMAPLODBIAS = 19, D3DTSS_MAXMIPLEVEL = 20, D3DTSS_MAXANISOTROPY = 21,
    D3DTSS_BUMPENVLSCALE = 22, D3DTSS_BUMPENVLOFFSET = 23, D3DTSS_TEXTURETRANSFORMFLAGS = 24,
};
#define D3DTSS_COUNT 25

/* D3DTEXTUREOP */
enum {
    D3DTOP_DISABLE = 1, D3DTOP_SELECTARG1, D3DTOP_SELECTARG2, D3DTOP_MODULATE,
    D3DTOP_MODULATE2X, D3DTOP_MODULATE4X, D3DTOP_ADD, D3DTOP_ADDSIGNED, D3DTOP_ADDSIGNED2X,
    D3DTOP_SUBTRACT, D3DTOP_ADDSMOOTH, D3DTOP_BLENDDIFFUSEALPHA, D3DTOP_BLENDTEXTUREALPHA,
    D3DTOP_BLENDFACTORALPHA, D3DTOP_BLENDTEXTUREALPHAPM, D3DTOP_BLENDCURRENTALPHA,
    D3DTOP_PREMODULATE, D3DTOP_MODULATEALPHA_ADDCOLOR, D3DTOP_MODULATECOLOR_ADDALPHA,
    D3DTOP_MODULATEINVALPHA_ADDCOLOR, D3DTOP_MODULATEINVCOLOR_ADDALPHA, D3DTOP_BUMPENVMAP,
    D3DTOP_BUMPENVMAPLUMINANCE, D3DTOP_DOTPRODUCT3,
};
#define D3DTA_SELECTMASK     0x0000000f
#define D3DTA_DIFFUSE        0x00000000
#define D3DTA_CURRENT        0x00000001
#define D3DTA_TEXTURE        0x00000002
#define D3DTA_TFACTOR        0x00000003
#define D3DTA_SPECULAR       0x00000004
#define D3DTA_COMPLEMENT     0x00000010
#define D3DTA_ALPHAREPLICATE 0x00000020

enum { D3DTADDRESS_WRAP = 1, D3DTADDRESS_MIRROR, D3DTADDRESS_CLAMP, D3DTADDRESS_BORDER };
enum { D3DTFG_POINT = 1, D3DTFG_LINEAR, D3DTFG_FLATCUBIC, D3DTFG_GAUSSIANCUBIC, D3DTFG_ANISOTROPIC };
enum { D3DTFN_POINT = 1, D3DTFN_LINEAR, D3DTFN_ANISOTROPIC };
enum { D3DTFP_NONE = 1, D3DTFP_POINT, D3DTFP_LINEAR };

#define D3DCLEAR_TARGET  0x00000001
#define D3DCLEAR_ZBUFFER 0x00000002
#define D3DCLEAR_STENCIL 0x00000004

#define D3DFVF_POSITION_MASK  0x00e
#define D3DFVF_XYZ            0x002
#define D3DFVF_XYZRHW         0x004
#define D3DFVF_XYZB1          0x006
#define D3DFVF_XYZB5          0x00e
#define D3DFVF_NORMAL         0x010
#define D3DFVF_RESERVED1      0x020
#define D3DFVF_DIFFUSE        0x040
#define D3DFVF_SPECULAR       0x080
#define D3DFVF_TEXCOUNT_MASK  0xf00
#define D3DFVF_TEXCOUNT_SHIFT 8

#define D3DVBCAPS_DONOTCLIP     0x00000001
#define D3DVBCAPS_SYSTEMMEMORY  0x00000800
#define D3DVBCAPS_WRITEONLY     0x00010000
#define D3DVBCAPS_OPTIMIZED     0x80000000

/* D3DDEVICEDESC7 caps bits */
#define D3DDEVCAPS_FLOATTLVERTEX        0x00000001
#define D3DDEVCAPS_EXECUTESYSTEMMEMORY  0x00000010
#define D3DDEVCAPS_EXECUTEVIDEOMEMORY   0x00000020
#define D3DDEVCAPS_TLVERTEXSYSTEMMEMORY 0x00000040
#define D3DDEVCAPS_TLVERTEXVIDEOMEMORY  0x00000080
#define D3DDEVCAPS_TEXTURESYSTEMMEMORY  0x00000100
#define D3DDEVCAPS_TEXTUREVIDEOMEMORY   0x00000200
#define D3DDEVCAPS_DRAWPRIMTLVERTEX     0x00000400
#define D3DDEVCAPS_CANRENDERAFTERFLIP   0x00000800
#define D3DDEVCAPS_DRAWPRIMITIVES2      0x00002000
#define D3DDEVCAPS_DRAWPRIMITIVES2EX    0x00008000
#define D3DDEVCAPS_HWRASTERIZATION      0x00080000

#define D3DPMISCCAPS_MASKZ   0x00000002
#define D3DPMISCCAPS_CULLNONE 0x00000010
#define D3DPMISCCAPS_CULLCW  0x00000020
#define D3DPMISCCAPS_CULLCCW 0x00000040

#define D3DPRASTERCAPS_DITHER        0x00000001
#define D3DPRASTERCAPS_ROP2          0x00000002
#define D3DPRASTERCAPS_ZTEST         0x00000010
#define D3DPRASTERCAPS_SUBPIXEL      0x00000020
#define D3DPRASTERCAPS_FOGVERTEX     0x00000080
#define D3DPRASTERCAPS_FOGTABLE      0x00000100
#define D3DPRASTERCAPS_MIPMAPLODBIAS 0x00002000
#define D3DPRASTERCAPS_ZBIAS         0x00004000
#define D3DPRASTERCAPS_WBUFFER       0x00040000
#define D3DPRASTERCAPS_WFOG          0x00100000
#define D3DPRASTERCAPS_ZFOG          0x00200000

#define D3DPSHADECAPS_COLORFLATRGB       0x00000002
#define D3DPSHADECAPS_COLORGOURAUDRGB    0x00000008
#define D3DPSHADECAPS_SPECULARFLATRGB    0x00000080
#define D3DPSHADECAPS_SPECULARGOURAUDRGB 0x00000200
#define D3DPSHADECAPS_ALPHAFLATBLEND     0x00001000
#define D3DPSHADECAPS_ALPHAGOURAUDBLEND  0x00004000
#define D3DPSHADECAPS_FOGFLAT            0x00040000
#define D3DPSHADECAPS_FOGGOURAUD         0x00080000

#define D3DPTEXTURECAPS_PERSPECTIVE   0x00000001
#define D3DPTEXTURECAPS_POW2          0x00000002
#define D3DPTEXTURECAPS_ALPHA         0x00000004
#define D3DPTEXTURECAPS_SQUAREONLY    0x00000020
#define D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE 0x00000040
#define D3DPTEXTURECAPS_ALPHAPALETTE  0x00000080

#define D3DPTFILTERCAPS_NEAREST          0x00000001
#define D3DPTFILTERCAPS_LINEAR           0x00000002
#define D3DPTFILTERCAPS_MIPNEAREST       0x00000004
#define D3DPTFILTERCAPS_MIPLINEAR        0x00000008
#define D3DPTFILTERCAPS_LINEARMIPNEAREST 0x00000010
#define D3DPTFILTERCAPS_LINEARMIPLINEAR  0x00000020
#define D3DPTFILTERCAPS_MINFPOINT        0x00000100
#define D3DPTFILTERCAPS_MINFLINEAR       0x00000200
#define D3DPTFILTERCAPS_MIPFPOINT        0x00010000
#define D3DPTFILTERCAPS_MIPFLINEAR       0x00020000
#define D3DPTFILTERCAPS_MAGFPOINT        0x01000000
#define D3DPTFILTERCAPS_MAGFLINEAR       0x02000000

#define D3DPTADDRESSCAPS_WRAP          0x00000001
#define D3DPTADDRESSCAPS_MIRROR        0x00000002
#define D3DPTADDRESSCAPS_CLAMP         0x00000004
#define D3DPTADDRESSCAPS_INDEPENDENTUV 0x00000010

/* dwTextureOpCaps: bit (op - 1) for D3DTOP op */
#define D3DTEXOPCAPS(op) (1u << ((op) - 1))

/* ---- GUIDs ---- */
#define DDRAW_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
    static const GUID name = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
DDRAW_GUID(IID_IUnknown,                0x00000000, 0x0000, 0x0000, 0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46);
DDRAW_GUID(IID_IDirectDraw,             0x6c14db80, 0xa733, 0x11ce, 0xa5,0x21,0x00,0x20,0xaf,0x0b,0xe5,0x60);
DDRAW_GUID(IID_IDirectDraw2,            0xb3a6f3e0, 0x2b43, 0x11cf, 0xa2,0xde,0x00,0xaa,0x00,0xb9,0x33,0x56);
DDRAW_GUID(IID_IDirectDraw4,            0x9c59509a, 0x39bd, 0x11d1, 0x8c,0x4a,0x00,0xc0,0x4f,0xd9,0x30,0xc5);
DDRAW_GUID(IID_IDirectDraw7,            0x15e65ec0, 0x3b9c, 0x11d2, 0xb9,0x2f,0x00,0x60,0x97,0x97,0xea,0x5b);
DDRAW_GUID(IID_IDirectDrawSurface7,     0x06675a80, 0x3b9b, 0x11d2, 0xb9,0x2f,0x00,0x60,0x97,0x97,0xea,0x5b);
DDRAW_GUID(IID_IDirectDrawGammaControl, 0x69c11c3e, 0xb46b, 0x11d1, 0xad,0x7a,0x00,0xc0,0x4f,0xc2,0x9b,0x4e);
DDRAW_GUID(IID_IDirectDrawClipper,      0x6c14db85, 0xa733, 0x11ce, 0xa5,0x21,0x00,0x20,0xaf,0x0b,0xe5,0x60);
DDRAW_GUID(IID_IDirect3D7,              0xf5049e77, 0x4861, 0x11d2, 0xa4,0x07,0x00,0xa0,0xc9,0x06,0x29,0xa8);
DDRAW_GUID(IID_IDirect3DTnLHalDevice,   0xf5049e78, 0x4861, 0x11d2, 0xa4,0x07,0x00,0xa0,0xc9,0x06,0x29,0xa8);
DDRAW_GUID(IID_IDirect3DDevice7,        0xf5049e79, 0x4861, 0x11d2, 0xa4,0x07,0x00,0xa0,0xc9,0x06,0x29,0xa8);
DDRAW_GUID(IID_IDirect3DVertexBuffer7,  0xf5049e7d, 0x4861, 0x11d2, 0xa4,0x07,0x00,0xa0,0xc9,0x06,0x29,0xa8);
DDRAW_GUID(IID_IDirect3DHALDevice,      0x84e63de0, 0x46aa, 0x11cf, 0x81,0x6f,0x00,0x00,0xc0,0x20,0x15,0x6e);
DDRAW_GUID(IID_IDirect3DRGBDevice,      0xa4665c60, 0x2673, 0x11cf, 0xa3,0x1a,0x00,0xaa,0x00,0xb9,0x33,0x56);

/* ---- COM interfaces ----
 * Every interface is a pointer to its vtable; ddraw.c's objects embed one
 * such pointer per interface they expose. Arguments not used by any caller
 * are typed loosely (void *), but every method has its exact SDK argument
 * count: stdcall callees pop their arguments. */
typedef struct IDirectDraw7 IDirectDraw7;
typedef struct IDirectDraw IDirectDraw;
typedef struct IDirectDrawSurface7 IDirectDrawSurface7;
typedef struct IDirectDrawClipper IDirectDrawClipper;
typedef struct IDirectDrawGammaControl IDirectDrawGammaControl;
typedef struct IDirect3D7 IDirect3D7;
typedef struct IDirect3DDevice7 IDirect3DDevice7;
typedef struct IDirect3DVertexBuffer7 IDirect3DVertexBuffer7;

typedef HRESULT (WINAPI *LPDDENUMMODESCALLBACK2)(DDSURFACEDESC2 *, void *);
typedef HRESULT (WINAPI *LPDDENUMMODESCALLBACK)(DDSURFACEDESC *, void *);
typedef HRESULT (WINAPI *LPDDENUMSURFACESCALLBACK7)(IDirectDrawSurface7 *, DDSURFACEDESC2 *, void *);
typedef HRESULT (WINAPI *LPD3DENUMDEVICESCALLBACK7)(LPSTR desc, LPSTR name, D3DDEVICEDESC7 *, void *);
typedef HRESULT (WINAPI *LPD3DENUMPIXELFORMATSCALLBACK)(DDPIXELFORMAT *, void *);
typedef BOOL (WINAPI *LPDDENUMCALLBACKA)(GUID *, LPSTR desc, LPSTR name, void *ctx);
typedef BOOL (WINAPI *LPDDENUMCALLBACKW)(GUID *, LPWSTR desc, LPWSTR name, void *ctx);
typedef BOOL (WINAPI *LPDDENUMCALLBACKEXA)(GUID *, LPSTR desc, LPSTR name, void *ctx, HMONITOR);

typedef struct {
    HRESULT (WINAPI *QueryInterface)(IDirectDraw7 *, REFIID, void **);
    ULONG (WINAPI *AddRef)(IDirectDraw7 *);
    ULONG (WINAPI *Release)(IDirectDraw7 *);
    HRESULT (WINAPI *Compact)(IDirectDraw7 *);
    HRESULT (WINAPI *CreateClipper)(IDirectDraw7 *, DWORD, IDirectDrawClipper **, IUnknown *);
    HRESULT (WINAPI *CreatePalette)(IDirectDraw7 *, DWORD, PALETTEENTRY *, void **, IUnknown *);
    HRESULT (WINAPI *CreateSurface)(IDirectDraw7 *, DDSURFACEDESC2 *, IDirectDrawSurface7 **, IUnknown *);
    HRESULT (WINAPI *DuplicateSurface)(IDirectDraw7 *, IDirectDrawSurface7 *, IDirectDrawSurface7 **);
    HRESULT (WINAPI *EnumDisplayModes)(IDirectDraw7 *, DWORD, DDSURFACEDESC2 *, void *, LPDDENUMMODESCALLBACK2);
    HRESULT (WINAPI *EnumSurfaces)(IDirectDraw7 *, DWORD, DDSURFACEDESC2 *, void *, LPDDENUMSURFACESCALLBACK7);
    HRESULT (WINAPI *FlipToGDISurface)(IDirectDraw7 *);
    HRESULT (WINAPI *GetCaps)(IDirectDraw7 *, DDCAPS *, DDCAPS *);
    HRESULT (WINAPI *GetDisplayMode)(IDirectDraw7 *, DDSURFACEDESC2 *);
    HRESULT (WINAPI *GetFourCCCodes)(IDirectDraw7 *, DWORD *, DWORD *);
    HRESULT (WINAPI *GetGDISurface)(IDirectDraw7 *, IDirectDrawSurface7 **);
    HRESULT (WINAPI *GetMonitorFrequency)(IDirectDraw7 *, DWORD *);
    HRESULT (WINAPI *GetScanLine)(IDirectDraw7 *, DWORD *);
    HRESULT (WINAPI *GetVerticalBlankStatus)(IDirectDraw7 *, BOOL *);
    HRESULT (WINAPI *Initialize)(IDirectDraw7 *, GUID *);
    HRESULT (WINAPI *RestoreDisplayMode)(IDirectDraw7 *);
    HRESULT (WINAPI *SetCooperativeLevel)(IDirectDraw7 *, HWND, DWORD);
    HRESULT (WINAPI *SetDisplayMode)(IDirectDraw7 *, DWORD, DWORD, DWORD, DWORD, DWORD);
    HRESULT (WINAPI *WaitForVerticalBlank)(IDirectDraw7 *, DWORD, HANDLE);
    HRESULT (WINAPI *GetAvailableVidMem)(IDirectDraw7 *, DDSCAPS2 *, DWORD *, DWORD *);
    HRESULT (WINAPI *GetSurfaceFromDC)(IDirectDraw7 *, HDC, IDirectDrawSurface7 **);
    HRESULT (WINAPI *RestoreAllSurfaces)(IDirectDraw7 *);
    HRESULT (WINAPI *TestCooperativeLevel)(IDirectDraw7 *);
    HRESULT (WINAPI *GetDeviceIdentifier)(IDirectDraw7 *, DDDEVICEIDENTIFIER2 *, DWORD);
    HRESULT (WINAPI *StartModeTest)(IDirectDraw7 *, SIZE *, DWORD, DWORD);
    HRESULT (WINAPI *EvaluateMode)(IDirectDraw7 *, DWORD, DWORD *);
} IDirectDraw7Vtbl;
struct IDirectDraw7 { const IDirectDraw7Vtbl *lpVtbl; };

/* IDirectDraw (version 1): the first 23 IDirectDraw7 slots, with version 1
 * surface descriptions and a 3-argument SetDisplayMode. */
typedef struct {
    HRESULT (WINAPI *QueryInterface)(IDirectDraw *, REFIID, void **);
    ULONG (WINAPI *AddRef)(IDirectDraw *);
    ULONG (WINAPI *Release)(IDirectDraw *);
    HRESULT (WINAPI *Compact)(IDirectDraw *);
    HRESULT (WINAPI *CreateClipper)(IDirectDraw *, DWORD, IDirectDrawClipper **, IUnknown *);
    HRESULT (WINAPI *CreatePalette)(IDirectDraw *, DWORD, PALETTEENTRY *, void **, IUnknown *);
    HRESULT (WINAPI *CreateSurface)(IDirectDraw *, DDSURFACEDESC *, void **, IUnknown *);
    HRESULT (WINAPI *DuplicateSurface)(IDirectDraw *, void *, void **);
    HRESULT (WINAPI *EnumDisplayModes)(IDirectDraw *, DWORD, DDSURFACEDESC *, void *, LPDDENUMMODESCALLBACK);
    HRESULT (WINAPI *EnumSurfaces)(IDirectDraw *, DWORD, DDSURFACEDESC *, void *, void *);
    HRESULT (WINAPI *FlipToGDISurface)(IDirectDraw *);
    HRESULT (WINAPI *GetCaps)(IDirectDraw *, DDCAPS *, DDCAPS *);
    HRESULT (WINAPI *GetDisplayMode)(IDirectDraw *, DDSURFACEDESC *);
    HRESULT (WINAPI *GetFourCCCodes)(IDirectDraw *, DWORD *, DWORD *);
    HRESULT (WINAPI *GetGDISurface)(IDirectDraw *, void **);
    HRESULT (WINAPI *GetMonitorFrequency)(IDirectDraw *, DWORD *);
    HRESULT (WINAPI *GetScanLine)(IDirectDraw *, DWORD *);
    HRESULT (WINAPI *GetVerticalBlankStatus)(IDirectDraw *, BOOL *);
    HRESULT (WINAPI *Initialize)(IDirectDraw *, GUID *);
    HRESULT (WINAPI *RestoreDisplayMode)(IDirectDraw *);
    HRESULT (WINAPI *SetCooperativeLevel)(IDirectDraw *, HWND, DWORD);
    HRESULT (WINAPI *SetDisplayMode)(IDirectDraw *, DWORD, DWORD, DWORD);
    HRESULT (WINAPI *WaitForVerticalBlank)(IDirectDraw *, DWORD, HANDLE);
} IDirectDrawVtbl;
struct IDirectDraw { const IDirectDrawVtbl *lpVtbl; };

typedef struct {
    HRESULT (WINAPI *QueryInterface)(IDirectDrawSurface7 *, REFIID, void **);
    ULONG (WINAPI *AddRef)(IDirectDrawSurface7 *);
    ULONG (WINAPI *Release)(IDirectDrawSurface7 *);
    HRESULT (WINAPI *AddAttachedSurface)(IDirectDrawSurface7 *, IDirectDrawSurface7 *);
    HRESULT (WINAPI *AddOverlayDirtyRect)(IDirectDrawSurface7 *, RECT *);
    HRESULT (WINAPI *Blt)(IDirectDrawSurface7 *, RECT *, IDirectDrawSurface7 *, RECT *, DWORD, DDBLTFX *);
    HRESULT (WINAPI *BltBatch)(IDirectDrawSurface7 *, void *, DWORD, DWORD);
    HRESULT (WINAPI *BltFast)(IDirectDrawSurface7 *, DWORD, DWORD, IDirectDrawSurface7 *, RECT *, DWORD);
    HRESULT (WINAPI *DeleteAttachedSurface)(IDirectDrawSurface7 *, DWORD, IDirectDrawSurface7 *);
    HRESULT (WINAPI *EnumAttachedSurfaces)(IDirectDrawSurface7 *, void *, LPDDENUMSURFACESCALLBACK7);
    HRESULT (WINAPI *EnumOverlayZOrders)(IDirectDrawSurface7 *, DWORD, void *, LPDDENUMSURFACESCALLBACK7);
    HRESULT (WINAPI *Flip)(IDirectDrawSurface7 *, IDirectDrawSurface7 *, DWORD);
    HRESULT (WINAPI *GetAttachedSurface)(IDirectDrawSurface7 *, DDSCAPS2 *, IDirectDrawSurface7 **);
    HRESULT (WINAPI *GetBltStatus)(IDirectDrawSurface7 *, DWORD);
    HRESULT (WINAPI *GetCaps)(IDirectDrawSurface7 *, DDSCAPS2 *);
    HRESULT (WINAPI *GetClipper)(IDirectDrawSurface7 *, IDirectDrawClipper **);
    HRESULT (WINAPI *GetColorKey)(IDirectDrawSurface7 *, DWORD, DDCOLORKEY *);
    HRESULT (WINAPI *GetDC)(IDirectDrawSurface7 *, HDC *);
    HRESULT (WINAPI *GetFlipStatus)(IDirectDrawSurface7 *, DWORD);
    HRESULT (WINAPI *GetOverlayPosition)(IDirectDrawSurface7 *, LONG *, LONG *);
    HRESULT (WINAPI *GetPalette)(IDirectDrawSurface7 *, void **);
    HRESULT (WINAPI *GetPixelFormat)(IDirectDrawSurface7 *, DDPIXELFORMAT *);
    HRESULT (WINAPI *GetSurfaceDesc)(IDirectDrawSurface7 *, DDSURFACEDESC2 *);
    HRESULT (WINAPI *Initialize)(IDirectDrawSurface7 *, IDirectDraw *, DDSURFACEDESC2 *);
    HRESULT (WINAPI *IsLost)(IDirectDrawSurface7 *);
    HRESULT (WINAPI *Lock)(IDirectDrawSurface7 *, RECT *, DDSURFACEDESC2 *, DWORD, HANDLE);
    HRESULT (WINAPI *ReleaseDC)(IDirectDrawSurface7 *, HDC);
    HRESULT (WINAPI *Restore)(IDirectDrawSurface7 *);
    HRESULT (WINAPI *SetClipper)(IDirectDrawSurface7 *, IDirectDrawClipper *);
    HRESULT (WINAPI *SetColorKey)(IDirectDrawSurface7 *, DWORD, DDCOLORKEY *);
    HRESULT (WINAPI *SetOverlayPosition)(IDirectDrawSurface7 *, LONG, LONG);
    HRESULT (WINAPI *SetPalette)(IDirectDrawSurface7 *, void *);
    HRESULT (WINAPI *Unlock)(IDirectDrawSurface7 *, RECT *);
    HRESULT (WINAPI *UpdateOverlay)(IDirectDrawSurface7 *, RECT *, IDirectDrawSurface7 *, RECT *, DWORD, void *);
    HRESULT (WINAPI *UpdateOverlayDisplay)(IDirectDrawSurface7 *, DWORD);
    HRESULT (WINAPI *UpdateOverlayZOrder)(IDirectDrawSurface7 *, DWORD, IDirectDrawSurface7 *);
    HRESULT (WINAPI *GetDDInterface)(IDirectDrawSurface7 *, void **);
    HRESULT (WINAPI *PageLock)(IDirectDrawSurface7 *, DWORD);
    HRESULT (WINAPI *PageUnlock)(IDirectDrawSurface7 *, DWORD);
    HRESULT (WINAPI *SetSurfaceDesc)(IDirectDrawSurface7 *, DDSURFACEDESC2 *, DWORD);
    HRESULT (WINAPI *SetPrivateData)(IDirectDrawSurface7 *, REFGUID, void *, DWORD, DWORD);
    HRESULT (WINAPI *GetPrivateData)(IDirectDrawSurface7 *, REFGUID, void *, DWORD *);
    HRESULT (WINAPI *FreePrivateData)(IDirectDrawSurface7 *, REFGUID);
    HRESULT (WINAPI *GetUniquenessValue)(IDirectDrawSurface7 *, DWORD *);
    HRESULT (WINAPI *ChangeUniquenessValue)(IDirectDrawSurface7 *);
    HRESULT (WINAPI *SetPriority)(IDirectDrawSurface7 *, DWORD);
    HRESULT (WINAPI *GetPriority)(IDirectDrawSurface7 *, DWORD *);
    HRESULT (WINAPI *SetLOD)(IDirectDrawSurface7 *, DWORD);
    HRESULT (WINAPI *GetLOD)(IDirectDrawSurface7 *, DWORD *);
} IDirectDrawSurface7Vtbl;
struct IDirectDrawSurface7 { const IDirectDrawSurface7Vtbl *lpVtbl; };

typedef struct {
    HRESULT (WINAPI *QueryInterface)(IDirectDrawClipper *, REFIID, void **);
    ULONG (WINAPI *AddRef)(IDirectDrawClipper *);
    ULONG (WINAPI *Release)(IDirectDrawClipper *);
    HRESULT (WINAPI *GetClipList)(IDirectDrawClipper *, RECT *, void *, DWORD *);
    HRESULT (WINAPI *GetHWnd)(IDirectDrawClipper *, HWND *);
    HRESULT (WINAPI *Initialize)(IDirectDrawClipper *, IDirectDraw *, DWORD);
    HRESULT (WINAPI *IsClipListChanged)(IDirectDrawClipper *, BOOL *);
    HRESULT (WINAPI *SetClipList)(IDirectDrawClipper *, void *, DWORD);
    HRESULT (WINAPI *SetHWnd)(IDirectDrawClipper *, DWORD, HWND);
} IDirectDrawClipperVtbl;
struct IDirectDrawClipper { const IDirectDrawClipperVtbl *lpVtbl; };

typedef struct {
    HRESULT (WINAPI *QueryInterface)(IDirectDrawGammaControl *, REFIID, void **);
    ULONG (WINAPI *AddRef)(IDirectDrawGammaControl *);
    ULONG (WINAPI *Release)(IDirectDrawGammaControl *);
    HRESULT (WINAPI *GetGammaRamp)(IDirectDrawGammaControl *, DWORD, DDGAMMARAMP *);
    HRESULT (WINAPI *SetGammaRamp)(IDirectDrawGammaControl *, DWORD, DDGAMMARAMP *);
} IDirectDrawGammaControlVtbl;
struct IDirectDrawGammaControl { const IDirectDrawGammaControlVtbl *lpVtbl; };

typedef struct {
    HRESULT (WINAPI *QueryInterface)(IDirect3D7 *, REFIID, void **);
    ULONG (WINAPI *AddRef)(IDirect3D7 *);
    ULONG (WINAPI *Release)(IDirect3D7 *);
    HRESULT (WINAPI *EnumDevices)(IDirect3D7 *, LPD3DENUMDEVICESCALLBACK7, void *);
    HRESULT (WINAPI *CreateDevice)(IDirect3D7 *, REFCLSID, IDirectDrawSurface7 *, IDirect3DDevice7 **);
    HRESULT (WINAPI *CreateVertexBuffer)(IDirect3D7 *, D3DVERTEXBUFFERDESC *, IDirect3DVertexBuffer7 **, DWORD);
    HRESULT (WINAPI *EnumZBufferFormats)(IDirect3D7 *, REFCLSID, LPD3DENUMPIXELFORMATSCALLBACK, void *);
    HRESULT (WINAPI *EvictManagedTextures)(IDirect3D7 *);
} IDirect3D7Vtbl;
struct IDirect3D7 { const IDirect3D7Vtbl *lpVtbl; };

typedef struct {
    HRESULT (WINAPI *QueryInterface)(IDirect3DDevice7 *, REFIID, void **);
    ULONG (WINAPI *AddRef)(IDirect3DDevice7 *);
    ULONG (WINAPI *Release)(IDirect3DDevice7 *);
    HRESULT (WINAPI *GetCaps)(IDirect3DDevice7 *, D3DDEVICEDESC7 *);
    HRESULT (WINAPI *EnumTextureFormats)(IDirect3DDevice7 *, LPD3DENUMPIXELFORMATSCALLBACK, void *);
    HRESULT (WINAPI *BeginScene)(IDirect3DDevice7 *);
    HRESULT (WINAPI *EndScene)(IDirect3DDevice7 *);
    HRESULT (WINAPI *GetDirect3D)(IDirect3DDevice7 *, IDirect3D7 **);
    HRESULT (WINAPI *SetRenderTarget)(IDirect3DDevice7 *, IDirectDrawSurface7 *, DWORD);
    HRESULT (WINAPI *GetRenderTarget)(IDirect3DDevice7 *, IDirectDrawSurface7 **);
    HRESULT (WINAPI *Clear)(IDirect3DDevice7 *, DWORD, D3DRECT *, DWORD, D3DCOLOR, D3DVALUE, DWORD);
    HRESULT (WINAPI *SetTransform)(IDirect3DDevice7 *, DWORD, D3DMATRIX *);
    HRESULT (WINAPI *GetTransform)(IDirect3DDevice7 *, DWORD, D3DMATRIX *);
    HRESULT (WINAPI *SetViewport)(IDirect3DDevice7 *, D3DVIEWPORT7 *);
    HRESULT (WINAPI *MultiplyTransform)(IDirect3DDevice7 *, DWORD, D3DMATRIX *);
    HRESULT (WINAPI *GetViewport)(IDirect3DDevice7 *, D3DVIEWPORT7 *);
    HRESULT (WINAPI *SetMaterial)(IDirect3DDevice7 *, D3DMATERIAL7 *);
    HRESULT (WINAPI *GetMaterial)(IDirect3DDevice7 *, D3DMATERIAL7 *);
    HRESULT (WINAPI *SetLight)(IDirect3DDevice7 *, DWORD, D3DLIGHT7 *);
    HRESULT (WINAPI *GetLight)(IDirect3DDevice7 *, DWORD, D3DLIGHT7 *);
    HRESULT (WINAPI *SetRenderState)(IDirect3DDevice7 *, DWORD, DWORD);
    HRESULT (WINAPI *GetRenderState)(IDirect3DDevice7 *, DWORD, DWORD *);
    HRESULT (WINAPI *BeginStateBlock)(IDirect3DDevice7 *);
    HRESULT (WINAPI *EndStateBlock)(IDirect3DDevice7 *, DWORD *);
    HRESULT (WINAPI *PreLoad)(IDirect3DDevice7 *, IDirectDrawSurface7 *);
    HRESULT (WINAPI *DrawPrimitive)(IDirect3DDevice7 *, DWORD, DWORD, void *, DWORD, DWORD);
    HRESULT (WINAPI *DrawIndexedPrimitive)(IDirect3DDevice7 *, DWORD, DWORD, void *, DWORD, WORD *, DWORD, DWORD);
    HRESULT (WINAPI *SetClipStatus)(IDirect3DDevice7 *, D3DCLIPSTATUS *);
    HRESULT (WINAPI *GetClipStatus)(IDirect3DDevice7 *, D3DCLIPSTATUS *);
    HRESULT (WINAPI *DrawPrimitiveStrided)(IDirect3DDevice7 *, DWORD, DWORD, D3DDRAWPRIMITIVESTRIDEDDATA *, DWORD, DWORD);
    HRESULT (WINAPI *DrawIndexedPrimitiveStrided)(IDirect3DDevice7 *, DWORD, DWORD, D3DDRAWPRIMITIVESTRIDEDDATA *, DWORD, WORD *, DWORD, DWORD);
    HRESULT (WINAPI *DrawPrimitiveVB)(IDirect3DDevice7 *, DWORD, IDirect3DVertexBuffer7 *, DWORD, DWORD, DWORD);
    HRESULT (WINAPI *DrawIndexedPrimitiveVB)(IDirect3DDevice7 *, DWORD, IDirect3DVertexBuffer7 *, DWORD, DWORD, WORD *, DWORD, DWORD);
    HRESULT (WINAPI *ComputeSphereVisibility)(IDirect3DDevice7 *, D3DVECTOR *, D3DVALUE *, DWORD, DWORD, DWORD *);
    HRESULT (WINAPI *GetTexture)(IDirect3DDevice7 *, DWORD, IDirectDrawSurface7 **);
    HRESULT (WINAPI *SetTexture)(IDirect3DDevice7 *, DWORD, IDirectDrawSurface7 *);
    HRESULT (WINAPI *GetTextureStageState)(IDirect3DDevice7 *, DWORD, DWORD, DWORD *);
    HRESULT (WINAPI *SetTextureStageState)(IDirect3DDevice7 *, DWORD, DWORD, DWORD);
    HRESULT (WINAPI *ValidateDevice)(IDirect3DDevice7 *, DWORD *);
    HRESULT (WINAPI *ApplyStateBlock)(IDirect3DDevice7 *, DWORD);
    HRESULT (WINAPI *CaptureStateBlock)(IDirect3DDevice7 *, DWORD);
    HRESULT (WINAPI *DeleteStateBlock)(IDirect3DDevice7 *, DWORD);
    HRESULT (WINAPI *CreateStateBlock)(IDirect3DDevice7 *, DWORD, DWORD *);
    HRESULT (WINAPI *Load)(IDirect3DDevice7 *, IDirectDrawSurface7 *, POINT *, IDirectDrawSurface7 *, RECT *, DWORD);
    HRESULT (WINAPI *LightEnable)(IDirect3DDevice7 *, DWORD, BOOL);
    HRESULT (WINAPI *GetLightEnable)(IDirect3DDevice7 *, DWORD, BOOL *);
    HRESULT (WINAPI *SetClipPlane)(IDirect3DDevice7 *, DWORD, D3DVALUE *);
    HRESULT (WINAPI *GetClipPlane)(IDirect3DDevice7 *, DWORD, D3DVALUE *);
    HRESULT (WINAPI *GetInfo)(IDirect3DDevice7 *, DWORD, void *, DWORD);
} IDirect3DDevice7Vtbl;
struct IDirect3DDevice7 { const IDirect3DDevice7Vtbl *lpVtbl; };

typedef struct {
    HRESULT (WINAPI *QueryInterface)(IDirect3DVertexBuffer7 *, REFIID, void **);
    ULONG (WINAPI *AddRef)(IDirect3DVertexBuffer7 *);
    ULONG (WINAPI *Release)(IDirect3DVertexBuffer7 *);
    HRESULT (WINAPI *Lock)(IDirect3DVertexBuffer7 *, DWORD, void **, DWORD *);
    HRESULT (WINAPI *Unlock)(IDirect3DVertexBuffer7 *);
    HRESULT (WINAPI *ProcessVertices)(IDirect3DVertexBuffer7 *, DWORD, DWORD, DWORD, IDirect3DVertexBuffer7 *, DWORD, IDirect3DDevice7 *, DWORD);
    HRESULT (WINAPI *GetVertexBufferDesc)(IDirect3DVertexBuffer7 *, D3DVERTEXBUFFERDESC *);
    HRESULT (WINAPI *Optimize)(IDirect3DVertexBuffer7 *, IDirect3DDevice7 *, DWORD);
    HRESULT (WINAPI *ProcessVerticesStrided)(IDirect3DVertexBuffer7 *, DWORD, DWORD, DWORD, D3DDRAWPRIMITIVESTRIDEDDATA *, DWORD, IDirect3DDevice7 *, DWORD);
} IDirect3DVertexBuffer7Vtbl;
struct IDirect3DVertexBuffer7 { const IDirect3DVertexBuffer7Vtbl *lpVtbl; };

/* ---- Layout checks: SDK sizes and the vtable offsets D3DDrv.dll uses ---- */
_Static_assert(sizeof(DDPIXELFORMAT) == 32, "DDPIXELFORMAT");
_Static_assert(sizeof(DDSCAPS2) == 16, "DDSCAPS2");
_Static_assert(sizeof(DDSURFACEDESC2) == 0x7c, "DDSURFACEDESC2");
_Static_assert(offsetof(DDSURFACEDESC2, lpSurface) == 0x24, "DDSURFACEDESC2.lpSurface");
_Static_assert(offsetof(DDSURFACEDESC2, ddpfPixelFormat) == 0x48, "DDSURFACEDESC2.ddpf");
_Static_assert(offsetof(DDSURFACEDESC2, ddsCaps) == 0x68, "DDSURFACEDESC2.ddsCaps");
_Static_assert(sizeof(DDSURFACEDESC) == 0x6c, "DDSURFACEDESC");
_Static_assert(sizeof(DDCAPS) == 0x17c, "DDCAPS (DX7)");
_Static_assert(offsetof(DDCAPS, dwVidMemTotal) == 0x3c, "DDCAPS.dwVidMemTotal");
_Static_assert(offsetof(DDCAPS, dwVidMemFree) == 0x40, "DDCAPS.dwVidMemFree");
_Static_assert(offsetof(DDCAPS, ddsCaps) == 0x16c, "DDCAPS.ddsCaps");
_Static_assert(sizeof(DDDEVICEIDENTIFIER2) == 0x42c, "DDDEVICEIDENTIFIER2");
_Static_assert(offsetof(DDDEVICEIDENTIFIER2, dwVendorId) == 0x408, "DDDEVICEIDENTIFIER2.dwVendorId");
_Static_assert(sizeof(DDGAMMARAMP) == 1536, "DDGAMMARAMP");
_Static_assert(sizeof(DDBLTFX) == 100, "DDBLTFX");
_Static_assert(offsetof(DDBLTFX, dwFillColor) == 0x50, "DDBLTFX.dwFillColor");
_Static_assert(sizeof(D3DPRIMCAPS) == 56, "D3DPRIMCAPS");
_Static_assert(sizeof(D3DDEVICEDESC7) == 0xec, "D3DDEVICEDESC7");
_Static_assert(offsetof(D3DDEVICEDESC7, dpcTriCaps) == 0x3c, "D3DDEVICEDESC7.dpcTriCaps");
_Static_assert(offsetof(D3DDEVICEDESC7, dwMaxTextureAspectRatio) == 0x90, "D3DDEVICEDESC7.aspect");
_Static_assert(offsetof(D3DDEVICEDESC7, dwTextureOpCaps) == 0xb4, "D3DDEVICEDESC7.dwTextureOpCaps");
_Static_assert(offsetof(D3DDEVICEDESC7, wMaxTextureBlendStages) == 0xb8, "D3DDEVICEDESC7.stages");
_Static_assert(offsetof(D3DDEVICEDESC7, deviceGUID) == 0xc4, "D3DDEVICEDESC7.deviceGUID");
_Static_assert(sizeof(D3DVIEWPORT7) == 24, "D3DVIEWPORT7");
_Static_assert(sizeof(D3DMATRIX) == 64, "D3DMATRIX");
_Static_assert(sizeof(D3DMATERIAL7) == 68, "D3DMATERIAL7");
_Static_assert(sizeof(D3DLIGHT7) == 104, "D3DLIGHT7");
_Static_assert(sizeof(D3DCLIPSTATUS) == 32, "D3DCLIPSTATUS");
_Static_assert(sizeof(D3DVERTEXBUFFERDESC) == 16, "D3DVERTEXBUFFERDESC");
_Static_assert(sizeof(D3DDRAWPRIMITIVESTRIDEDDATA) == 96, "D3DDRAWPRIMITIVESTRIDEDDATA");

#define DDRAW_VTOFF(type, m, off) _Static_assert(offsetof(type, m) == (off), #type "." #m)
DDRAW_VTOFF(IDirectDraw7Vtbl, CreateClipper, 0x10);
DDRAW_VTOFF(IDirectDraw7Vtbl, CreateSurface, 0x18);
DDRAW_VTOFF(IDirectDraw7Vtbl, EnumDisplayModes, 0x20);
DDRAW_VTOFF(IDirectDraw7Vtbl, FlipToGDISurface, 0x28);
DDRAW_VTOFF(IDirectDraw7Vtbl, GetCaps, 0x2c);
DDRAW_VTOFF(IDirectDraw7Vtbl, RestoreDisplayMode, 0x4c);
DDRAW_VTOFF(IDirectDraw7Vtbl, SetCooperativeLevel, 0x50);
DDRAW_VTOFF(IDirectDraw7Vtbl, SetDisplayMode, 0x54);
DDRAW_VTOFF(IDirectDraw7Vtbl, GetAvailableVidMem, 0x5c);
DDRAW_VTOFF(IDirectDraw7Vtbl, TestCooperativeLevel, 0x68);
DDRAW_VTOFF(IDirectDraw7Vtbl, GetDeviceIdentifier, 0x6c);
DDRAW_VTOFF(IDirectDraw7Vtbl, EvaluateMode, 0x74);
DDRAW_VTOFF(IDirectDrawVtbl, WaitForVerticalBlank, 0x58);
DDRAW_VTOFF(IDirectDrawSurface7Vtbl, AddAttachedSurface, 0x0c);
DDRAW_VTOFF(IDirectDrawSurface7Vtbl, Blt, 0x14);
DDRAW_VTOFF(IDirectDrawSurface7Vtbl, Flip, 0x2c);
DDRAW_VTOFF(IDirectDrawSurface7Vtbl, GetAttachedSurface, 0x30);
DDRAW_VTOFF(IDirectDrawSurface7Vtbl, GetPixelFormat, 0x54);
DDRAW_VTOFF(IDirectDrawSurface7Vtbl, GetSurfaceDesc, 0x58);
DDRAW_VTOFF(IDirectDrawSurface7Vtbl, IsLost, 0x60);
DDRAW_VTOFF(IDirectDrawSurface7Vtbl, Lock, 0x64);
DDRAW_VTOFF(IDirectDrawSurface7Vtbl, SetClipper, 0x70);
DDRAW_VTOFF(IDirectDrawSurface7Vtbl, Unlock, 0x80);
DDRAW_VTOFF(IDirectDrawSurface7Vtbl, GetDDInterface, 0x90);
DDRAW_VTOFF(IDirectDrawSurface7Vtbl, GetLOD, 0xc0);
DDRAW_VTOFF(IDirectDrawClipperVtbl, SetHWnd, 0x20);
DDRAW_VTOFF(IDirectDrawGammaControlVtbl, SetGammaRamp, 0x10);
DDRAW_VTOFF(IDirect3D7Vtbl, EnumDevices, 0x0c);
DDRAW_VTOFF(IDirect3D7Vtbl, CreateDevice, 0x10);
DDRAW_VTOFF(IDirect3D7Vtbl, CreateVertexBuffer, 0x14);
DDRAW_VTOFF(IDirect3D7Vtbl, EnumZBufferFormats, 0x18);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, GetCaps, 0x0c);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, EnumTextureFormats, 0x10);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, BeginScene, 0x14);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, EndScene, 0x18);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, Clear, 0x28);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, SetTransform, 0x2c);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, SetViewport, 0x34);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, SetRenderState, 0x50);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, DrawPrimitive, 0x64);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, DrawPrimitiveVB, 0x7c);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, DrawIndexedPrimitiveVB, 0x80);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, SetTexture, 0x8c);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, SetTextureStageState, 0x94);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, Load, 0xac);
DDRAW_VTOFF(IDirect3DDevice7Vtbl, GetInfo, 0xc0);
DDRAW_VTOFF(IDirect3DVertexBuffer7Vtbl, Lock, 0x0c);
DDRAW_VTOFF(IDirect3DVertexBuffer7Vtbl, Unlock, 0x10);
DDRAW_VTOFF(IDirect3DVertexBuffer7Vtbl, ProcessVerticesStrided, 0x20);
