/**
 * @file DDSFormat.h
 * @brief DDS 파일 머리의 고정 값과 DXGI 번호 표입니다. 읽는 쪽(`DDSLoader` · `Texture2D`)과 쓰는 쪽(`ImageFileWriter` · 텍스처 임포터)이 같은 값을 봅니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Engine/GraphicsCore/RHIFormat.h"

namespace sw
{
    /**
     * @struct DDSFormatSize
     * @brief DXGI 형식 하나의 블록 크기(가로 · 세로 화소)와 블록 바이트입니다. 압축 없는 형식은 1×1 블록 = 화소 하나입니다.
     */
    struct DDSFormatSize
    {
        uint32 _dxgiFormat;
        uint32 _blockWidth;
        uint32 _blockHeight;
        uint32 _blockBytes;
    };

    /** @brief DDS 머리의 DXGI 번호 하나의 값입니다 — 블록 크기와, 그 번호를 읽어 올리는 RHIFormat(없으면 Unknown — 크기만 알고 텍스처로는 못 올린다), 이름입니다. */
    struct DDSFormatRow
    {
        uint32      _blockWidth;
        uint32      _blockHeight;
        uint32      _blockBytes;
        RHIFormat   _format;
        const utf8* _pName; ///< `dxgiformat.h` 의 `DXGI_FORMAT_` 뒤 글자(엔진 번호는 `ENGINE_` 으로 시작한다). 임포트 규칙 · 로그가 쓴다
    };

    // 파일의 바이트 배치 그대로인 머리 구조체입니다(리틀 엔디언 기계에서 복사로 읽고 쓴다). 읽기(`DDSLoader`)와 쓰기(`ImageFileWriter`)가 같은 구조체를 써서 칸 순서가 갈라지지 않는다.
#pragma pack( push, 1 )
    /** @brief DDS_PIXELFORMAT 입니다. */
    struct DDSPixelFormatHeader
    {
        uint32 _size;
        uint32 _flags;
        uint32 _fourCC;
        uint32 _rgbBitCount;
        uint32 _rBitMask;
        uint32 _gBitMask;
        uint32 _bBitMask;
        uint32 _aBitMask;
    };

    /** @brief DDS_HEADER 입니다(파일 앞 매직 뒤). */
    struct DDSFileHeader
    {
        static constexpr uint32 kReserved1Count = 11; ///< dwReserved1[11]

        uint32               _size;
        uint32               _flags;
        uint32               _height;
        uint32               _width;
        uint32               _pitchOrLinearSize;
        uint32               _depth;
        uint32               _mipMapCount;
        uint32               _arrReserved1[kReserved1Count];
        DDSPixelFormatHeader _pixelFormat;
        uint32               _caps;
        uint32               _caps2;
        uint32               _caps3;
        uint32               _caps4;
        uint32               _reserved2;
    };

    /** @brief DDS_HEADER_DXT10 입니다(픽셀 형식 FourCC 가 "DX10" 일 때 DDS_HEADER 뒤). */
    struct DDSHeaderDxt10
    {
        uint32 _dxgiFormat;
        uint32 _dimension;
        uint32 _miscFlag;
        uint32 _arraySize;
        uint32 _miscFlags2;
    };
#pragma pack( pop )

    /**
     * @struct DDSFormat
     * @brief DDS 명세의 머리 상수입니다(Microsoft DDS_HEADER · DDS_PIXELFORMAT).
     */
    struct SW_API DDSFormat
    {
        /** @brief 파일 앞 네 바이트 "DDS " 입니다. */
        static constexpr uint32 kMagic = ByteOrderCodec::makeFourCC( "DDS " );
        /** @brief DX10 확장 머리가 뒤따른다는 픽셀 형식 FourCC 입니다. */
        static constexpr uint32 kDx10FourCC = ByteOrderCodec::makeFourCC( "DX10" );
        /** @brief DDS_HEADER 의 크기(바이트)입니다. */
        static constexpr uint32 kHeaderSize = 124;
        /** @brief DDS_PIXELFORMAT 의 크기(바이트)입니다. */
        static constexpr uint32 kPixelFormatSize = 32;
        /** @brief 머리 flags 의 늘 켜는 칸 DDSD_CAPS · HEIGHT · WIDTH · PIXELFORMAT 입니다. */
        static constexpr uint32 kHeaderFlagsRequired = 0x1u | 0x2u | 0x4u | 0x1000u;
        /** @brief 머리 flags DDSD_PITCH 입니다(압축 없는 형식 — `_pitchOrLinearSize` 가 행 바이트). */
        static constexpr uint32 kHeaderFlagPitch = 0x8u;
        /** @brief 머리 flags DDSD_MIPMAPCOUNT 입니다(`_mipMapCount` 를 읽으라는 표지). */
        static constexpr uint32 kHeaderFlagMipMapCount = 0x20000u;
        /** @brief 머리 flags DDSD_LINEARSIZE 입니다(블록 압축 형식 — `_pitchOrLinearSize` 가 밉 0 전체 바이트). */
        static constexpr uint32 kHeaderFlagLinearSize = 0x80000u;
        /** @brief caps DDSCAPS_TEXTURE 입니다(늘 켠다). */
        static constexpr uint32 kCapsTexture = 0x1000u;
        /** @brief caps DDSCAPS_COMPLEX 입니다(밉 사슬 · 큐브처럼 면이 둘 이상). */
        static constexpr uint32 kCapsComplex = 0x8u;
        /** @brief caps DDSCAPS_MIPMAP 입니다(밉 사슬이 있다). */
        static constexpr uint32 kCapsMipMap = 0x400000u;
        /** @brief DX10 머리 dimension D3D10_RESOURCE_DIMENSION_TEXTURE2D 입니다. */
        static constexpr uint32 kDx10DimensionTexture2D = 3;
        /** @brief 픽셀 형식 플래그 DDPF_FOURCC 입니다. */
        static constexpr uint32 kPixelFormatFourCCFlag = 0x4u;
        /** @brief 픽셀 형식 플래그 DDPF_RGB 입니다. */
        static constexpr uint32 kPixelFormatRGBFlag = 0x40u;
        /** @brief caps2 플래그 DDSCAPS2_CUBEMAP(옛 머리의 큐브 맵 — 면 여섯)입니다. */
        static constexpr uint32 kCaps2CubemapFlag = 0x200u;
        /** @brief DX10 머리 misc 플래그 D3D11_RESOURCE_MISC_TEXTURECUBE(배열 원소마다 면 여섯)입니다. */
        static constexpr uint32 kDx10MiscTextureCubeFlag = 0x4u;
        /** @brief 엔진 코드가 이름으로 적는 DXGI 번호입니다(dxgiformat.h). 표와 쓰는 쪽(`ImageFileWriter` · 임포스터 굽기 · 3 성분 실수 펴기 · 옛 머리 읽기)이 같은 상수를 본다. */
        static constexpr uint32 kDXGIR32G32B32A32Float       = 2;
        static constexpr uint32 kDXGIR16G16B16A16Float       = 10;
        static constexpr uint32 kDXGIR32G32Float             = 16;
        static constexpr uint32 kDXGIR8G8B8A8Unorm           = 28;
        static constexpr uint32 kDXGIR8G8B8A8UnormSRGB       = 29;
        static constexpr uint32 kDXGIR16G16Float             = 34;
        static constexpr uint32 kDXGIR32Float                = 41;
        static constexpr uint32 kDXGIR16Float                = 54;
        static constexpr uint32 kDXGIFormatBC1Unorm          = 71;
        static constexpr uint32 kDXGIFormatBC2Unorm          = 74;
        static constexpr uint32 kDXGIFormatBC3Unorm          = 77;
        static constexpr uint32 kDXGIFormatBC4Unorm          = 80;
        static constexpr uint32 kDXGIFormatBC5Unorm          = 83;
        static constexpr uint32 kDXGIFormatB8G8R8A8Unorm     = 87;
        static constexpr uint32 kDXGIFormatB8G8R8X8Unorm     = 88;
        static constexpr uint32 kDXGIFormatB8G8R8A8UnormSRGB = 91;
        /** @brief DX10 머리 형식 번호 DXGI_FORMAT_ASTC_4X4_UNORM 입니다(옛 dxgiformat.h · NVTT 와 같은 값 — 기억에 의존). 쿠킹한 형식 변형만 쓴다. */
        static constexpr uint32 kDXGIASTC4x4Unorm = 134;
        /** @brief DXGI_FORMAT_ASTC_4X4_UNORM_SRGB 입니다(UNORM 다음 번호, 기억에 의존). sRGB 규칙의 색 변형은 BC7_UNORM_SRGB 처럼 이 번호를 적는다. */
        static constexpr uint32 kDXGIASTC4x4UnormSRGB = 135;
        /** @brief 쿠킹한 형식 변형 전용 번호입니다. DXGI 에 ETC2 · EAC 가 없어 엔진이 정한다 — 파일은 이 엔진의 쿠킹본뿐이라 바깥 도구와 맞출 일이 없다. */
        static constexpr uint32 kEngineDXGIETC2RGBA8     = 1001;
        static constexpr uint32 kEngineDXGIEACR11        = 1002;
        static constexpr uint32 kEngineDXGIEACRG11       = 1003;
        static constexpr uint32 kEngineDXGIETC2RGBA8SRGB = 1004; ///< Vulkan `VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK` · GL `GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC` 자리

        /**
         * @brief 읽고 쓰는 DXGI 번호를 번호 오름차순으로 적은 표입니다. 로더의 블록 크기 · 텍스처의 RHIFormat · 쿠킹 변형의 머리 번호가 모두 이 표를 읽는다.
         * @details 번호가 드문 정수라 열거 색인 표 대신 정렬 맵을 이진 탐색한다(같은 번호 두 줄은 첫 호출에 맵 초기화 리스트의 겹침 검사가 단언한다). 형식 번호 · 이름의 정본은 이 표다(임포터 표는 번호만 들고
         *          이름을 여기서 읽는다). 블록 값은 DirectXTex `BitsPerPixel` · `ComputePitch` 와 같다. 압축 여부도 이 표가 정한다(블록 너비 > 1). `_SRGB` 번호는 sRGB RHIFormat 으로
         *          읽어 샘플러가 선형으로 풀고, 같은 RHIFormat 의 줄이 여럿이면(X 채널 변형) 맨 앞 줄이 쓰는 번호다.
         *          옛 머리 표 · 임포터 표가 가리키는 번호가 모두 여기 있는지, 줄의 블록이 그 RHIFormat 의 블록과 같은지, 임포터의 sRGB 번호가 짝 형식으로 읽히는지는 단위 테스트가 본다
         *          (`DDSLoaderTest.FormatSizeTableCoversTheLegacyTables` · `Texture2DMipLayoutTest.DDSRowBlocksMatchTheirFormat` · `EditorTexturePipelineTest.ImportFormatsAreInTheLoaderTable` ·
         *          `EditorTexturePipelineTest.SRGBNumbersLoadAsTheFormatPair`). 맵이라 컴파일 때 볼 수 없다.
         */
        [[nodiscard]] static const map<uint32, DDSFormatRow>& getFormatTable()
        {
            static const map<uint32, DDSFormatRow> s_mapFormatRow{
                {      kDXGIR32G32B32A32Float,        { 1, 1, 16, RHIFormat::R32G32B32A32_FLOAT, "R32G32B32A32_FLOAT" }},
                {                           6,              { 1, 1, 12, RHIFormat::R32G32B32_FLOAT, "R32G32B32_FLOAT" }},
                {      kDXGIR16G16B16A16Float,         { 1, 1, 8, RHIFormat::R16G16B16A16_FLOAT, "R16G16B16A16_FLOAT" }},
                {            kDXGIR32G32Float,                     { 1, 1, 8, RHIFormat::R32G32_FLOAT, "R32G32_FLOAT" }},
                {                          24,           { 1, 1, 4, RHIFormat::R10G10B10A2_UNORM, "R10G10B10A2_UNORM" }},
                {          kDXGIR8G8B8A8Unorm,                 { 1, 1, 4, RHIFormat::R8G8B8A8_UNORM, "R8G8B8A8_UNORM" }},
                {      kDXGIR8G8B8A8UnormSRGB,       { 1, 1, 4, RHIFormat::R8G8B8A8_UNORM_SRGB, "R8G8B8A8_UNORM_SRGB" }},
                {            kDXGIR16G16Float,                     { 1, 1, 4, RHIFormat::R16G16_FLOAT, "R16G16_FLOAT" }},
                {               kDXGIR32Float,                           { 1, 1, 4, RHIFormat::R32_FLOAT, "R32_FLOAT" }},
                {               kDXGIR16Float,                             { 1, 1, 2, RHIFormat::Unknown, "R16_FLOAT" }}, // 대응 RHIFormat 이 없다
                {                          61,                             { 1, 1, 1, RHIFormat::R8_UNORM, "R8_UNORM" }}, // 1 채널 마스크(DX10 머리) — 임포트 규칙 `format: R8_UNORM` 이 낸다
                {         kDXGIFormatBC1Unorm,                           { 4, 4, 8, RHIFormat::BC1_UNORM, "BC1_UNORM" }},
                {                          72,                 { 4, 4, 8, RHIFormat::BC1_UNORM_SRGB, "BC1_UNORM_SRGB" }},
                {         kDXGIFormatBC2Unorm,                          { 4, 4, 16, RHIFormat::BC2_UNORM, "BC2_UNORM" }},
                {                          75,                { 4, 4, 16, RHIFormat::BC2_UNORM_SRGB, "BC2_UNORM_SRGB" }},
                {         kDXGIFormatBC3Unorm,                          { 4, 4, 16, RHIFormat::BC3_UNORM, "BC3_UNORM" }},
                {                          78,                { 4, 4, 16, RHIFormat::BC3_UNORM_SRGB, "BC3_UNORM_SRGB" }},
                {         kDXGIFormatBC4Unorm,                           { 4, 4, 8, RHIFormat::BC4_UNORM, "BC4_UNORM" }},
                {         kDXGIFormatBC5Unorm,                          { 4, 4, 16, RHIFormat::BC5_UNORM, "BC5_UNORM" }},
                {    kDXGIFormatB8G8R8A8Unorm,                 { 1, 1, 4, RHIFormat::B8G8R8A8_UNORM, "B8G8R8A8_UNORM" }},
                {    kDXGIFormatB8G8R8X8Unorm,                 { 1, 1, 4, RHIFormat::B8G8R8A8_UNORM, "B8G8R8X8_UNORM" }}, // X 채널을 알파로 읽는다(불투명 텍스처라면 255)
                {kDXGIFormatB8G8R8A8UnormSRGB,       { 1, 1, 4, RHIFormat::B8G8R8A8_UNORM_SRGB, "B8G8R8A8_UNORM_SRGB" }},
                {                          95,                          { 4, 4, 16, RHIFormat::BC6H_UF16, "BC6H_UF16" }},
                {                          98,                          { 4, 4, 16, RHIFormat::BC7_UNORM, "BC7_UNORM" }},
                {                          99,                { 4, 4, 16, RHIFormat::BC7_UNORM_SRGB, "BC7_UNORM_SRGB" }},
                {           kDXGIASTC4x4Unorm,                { 4, 4, 16, RHIFormat::ASTC_4x4_UNORM, "ASTC_4X4_UNORM" }}, // 쿠킹한 형식 변형(`TextureFormatFamily`)
                {       kDXGIASTC4x4UnormSRGB,      { 4, 4, 16, RHIFormat::ASTC_4x4_UNORM_SRGB, "ASTC_4X4_UNORM_SRGB" }},
                {        kEngineDXGIETC2RGBA8,           { 4, 4, 16, RHIFormat::ETC2_RGBA8_UNORM, "ENGINE_ETC2_RGBA8" }},
                {           kEngineDXGIEACR11,                  { 4, 4, 8, RHIFormat::EAC_R11_UNORM, "ENGINE_EAC_R11" }},
                {          kEngineDXGIEACRG11,               { 4, 4, 16, RHIFormat::EAC_RG11_UNORM, "ENGINE_EAC_RG11" }},
                {    kEngineDXGIETC2RGBA8SRGB, { 4, 4, 16, RHIFormat::ETC2_RGBA8_UNORM_SRGB, "ENGINE_ETC2_RGBA8_SRGB" }},
            };
            return s_mapFormatRow;
        }

        /** @brief @p dxgiFormat 의 값입니다. 표에 없으면 nullptr 입니다(로더가 거절하고 텍스처는 Unknown 이다). */
        [[nodiscard]] static const DDSFormatRow* findRow( uint32 dxgiFormat )
        {
            const map<uint32, DDSFormatRow>& table = getFormatTable();
            const auto                       iter  = table.find( dxgiFormat );
            return iter != table.end() ? &iter->second : nullptr;
        }

        /** @brief @p dxgiFormat 의 블록 크기입니다. 표에 없으면 nullopt 입니다. */
        [[nodiscard]] static optional<DDSFormatSize> findFormatSize( uint32 dxgiFormat )
        {
            const DDSFormatRow* const pRow = findRow( dxgiFormat );
            if ( pRow == nullptr )
                return nullopt;
            return DDSFormatSize{ dxgiFormat, pRow->_blockWidth, pRow->_blockHeight, pRow->_blockBytes };
        }

        /** @brief @p format 을 DDS 머리에 적을 번호입니다(그 형식의 가장 작은 번호). sRGB 형식은 그 _SRGB 번호다. 표에 없으면 nullopt 입니다. */
        [[nodiscard]] static optional<uint32> findDXGIFormatOf( RHIFormat format )
        {
            for ( const auto& row : getFormatTable() )
            {
                if ( format != RHIFormat::Unknown && row.second._format == format )
                    return row.first;
            }
            return nullopt;
        }
    };

    static_assert( sizeof( DDSFileHeader ) == DDSFormat::kHeaderSize, "DDS_HEADER 는 124 바이트다" );
    static_assert( sizeof( DDSPixelFormatHeader ) == DDSFormat::kPixelFormatSize, "DDS_PIXELFORMAT 은 32 바이트다" );
} // namespace sw
