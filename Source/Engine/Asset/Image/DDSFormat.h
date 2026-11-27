/**
 * @file DDSFormat.h
 * @brief DDS 파일 머리의 고정 값과 DXGI 번호 표입니다. 읽는 쪽(`DDSLoader` · `Texture2D`)과 쓰는 쪽(`ImageFileWriter` · 텍스처 임포터)이 같은 값을 봅니다.
 */
#pragma once
#include "Core/Encoding/FourCCUtil.h"
#include "Core/Foundation/Expected.h"
#include "Core/Foundation/Types.h"

#include "Engine/Graphics/RHI/RHIEnums.h"

#include <algorithm>
#include <iterator>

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

    /** @brief DDS 머리의 DXGI 번호 하나입니다 — 블록 크기와, 그 번호를 읽어 올리는 RHIFormat(없으면 Unknown — 크기만 알고 텍스처로는 못 올린다). */
    struct DDSFormatRow
    {
        DDSFormatSize _size;
        RHIFormat     _format;
    };

    /**
     * @struct DDSFormat
     * @brief DDS 명세의 머리 상수입니다(Microsoft DDS_HEADER · DDS_PIXELFORMAT).
     */
    struct DDSFormat
    {
        /** @brief 파일 앞 네 바이트 "DDS " 입니다. */
        static constexpr uint32 kMagic = FourCCUtil::make( "DDS " );
        /** @brief DX10 확장 머리가 뒤따른다는 픽셀 형식 FourCC 입니다. */
        static constexpr uint32 kDx10FourCC = FourCCUtil::make( "DX10" );
        /** @brief DDS_HEADER 의 크기(바이트)입니다. */
        static constexpr uint32 kHeaderSize = 124;
        /** @brief DDS_PIXELFORMAT 의 크기(바이트)입니다. */
        static constexpr uint32 kPixelFormatSize = 32;
        /** @brief 픽셀 형식 플래그 DDPF_FOURCC 입니다. */
        static constexpr uint32 kPixelFormatFourCCFlag = 0x4u;
        /** @brief 픽셀 형식 플래그 DDPF_RGB 입니다. */
        static constexpr uint32 kPixelFormatRGBFlag = 0x40u;
        /** @brief caps2 플래그 DDSCAPS2_CUBEMAP(옛 머리의 큐브 맵 — 면 여섯)입니다. */
        static constexpr uint32 kCaps2CubemapFlag = 0x200u;
        /** @brief DX10 머리 misc 플래그 D3D11_RESOURCE_MISC_TEXTURECUBE(배열 원소마다 면 여섯)입니다. */
        static constexpr uint32 kDx10MiscTextureCubeFlag = 0x4u;
        /** @brief DX10 머리 형식 번호 DXGI_FORMAT_ASTC_4X4_UNORM 입니다(옛 dxgiformat.h · NVTT 와 같은 값 — 기억에 의존). 쿠킹한 형식 변형만 쓴다. */
        static constexpr uint32 kDXGIASTC4x4Unorm = 134;
        /** @brief 쿠킹한 형식 변형 전용 번호입니다. DXGI 에 ETC2 · EAC 가 없어 엔진이 정한다 — 파일은 이 엔진의 쿠킹본뿐이라 바깥 도구와 맞출 일이 없다. */
        static constexpr uint32 kEngineDXGIETC2RGBA8 = 1001;
        static constexpr uint32 kEngineDXGIEACR11    = 1002;
        static constexpr uint32 kEngineDXGIEACRG11   = 1003;

        /**
         * @brief 읽고 쓰는 DXGI 번호를 번호 오름차순으로 적은 표입니다. 로더의 블록 크기 · 텍스처의 RHIFormat · 쿠킹 변형의 머리 번호가 모두 이 표를 읽는다.
         * @details 번호가 드문 정수라 열거 색인 표 대신 정렬 쌍 배열을 이진 탐색한다(정렬 · 중복은 아래 static_assert). 형식 목록의 정본은 `Config/Editor/DdsFormats.json` 의 `dxgi_formats` 이고
         *          테스트가 이 표와 견준다. 블록 값은 DirectXTex `BitsPerPixel` · `ComputePitch` 와 같다. 압축 여부도 이 표가 정한다(블록 너비 > 1). 같은 RHIFormat 의 줄이 여럿이면
         *          (sRGB · X 채널 변형) 맨 앞 줄이 쓰는 번호다. sRGB 디코드는 아직 없어 선형으로 샘플링한다.
         */
        static constexpr DDSFormatRow kArrFormatRow[] = {
            {                   { 2, 1, 1, 16 }, RHIFormat::R32G32B32A32_FLOAT},
            {                   { 6, 1, 1, 12 },    RHIFormat::R32G32B32_FLOAT},
            {                   { 10, 1, 1, 8 }, RHIFormat::R16G16B16A16_FLOAT},
            {                   { 16, 1, 1, 8 },       RHIFormat::R32G32_FLOAT},
            {                   { 24, 1, 1, 4 },  RHIFormat::R10G10B10A2_UNORM},
            {                   { 28, 1, 1, 4 },     RHIFormat::R8G8B8A8_UNORM},
            {                   { 29, 1, 1, 4 },     RHIFormat::R8G8B8A8_UNORM}, // _SRGB
            {                   { 34, 1, 1, 4 },       RHIFormat::R16G16_FLOAT},
            {                   { 41, 1, 1, 4 },          RHIFormat::R32_FLOAT},
            {                   { 54, 1, 1, 2 },            RHIFormat::Unknown}, // R16_FLOAT — 대응 RHIFormat 이 없다
            {                   { 61, 1, 1, 1 },           RHIFormat::R8_UNORM}, // 1 채널 마스크(DX10 머리) — 임포트 규칙 `format: R8_UNORM` 이 낸다
            {                   { 71, 4, 4, 8 },          RHIFormat::BC1_UNORM},
            {                   { 72, 4, 4, 8 },          RHIFormat::BC1_UNORM}, // _SRGB
            {                  { 74, 4, 4, 16 },          RHIFormat::BC2_UNORM},
            {                  { 75, 4, 4, 16 },          RHIFormat::BC2_UNORM}, // _SRGB
            {                  { 77, 4, 4, 16 },          RHIFormat::BC3_UNORM},
            {                  { 78, 4, 4, 16 },          RHIFormat::BC3_UNORM}, // _SRGB
            {                   { 80, 4, 4, 8 },          RHIFormat::BC4_UNORM},
            {                  { 83, 4, 4, 16 },          RHIFormat::BC5_UNORM},
            {                   { 87, 1, 1, 4 },     RHIFormat::B8G8R8A8_UNORM},
            {                   { 88, 1, 1, 4 },     RHIFormat::B8G8R8A8_UNORM}, // B8G8R8X8 — X 채널을 알파로 읽는다(불투명 텍스처라면 255)
            {                   { 91, 1, 1, 4 },     RHIFormat::B8G8R8A8_UNORM}, // _SRGB
            {                  { 95, 4, 4, 16 },          RHIFormat::BC6H_UF16},
            {                  { 98, 4, 4, 16 },          RHIFormat::BC7_UNORM},
            {                  { 99, 4, 4, 16 },          RHIFormat::BC7_UNORM}, // _SRGB
            {   { kDXGIASTC4x4Unorm, 4, 4, 16 },     RHIFormat::ASTC_4x4_UNORM}, // 쿠킹한 형식 변형(`TextureFormatFamily`)
            {{ kEngineDXGIETC2RGBA8, 4, 4, 16 },   RHIFormat::ETC2_RGBA8_UNORM},
            {    { kEngineDXGIEACR11, 4, 4, 8 },      RHIFormat::EAC_R11_UNORM},
            {  { kEngineDXGIEACRG11, 4, 4, 16 },     RHIFormat::EAC_RG11_UNORM},
        };

        /** @brief @p dxgiFormat 의 줄입니다. 표에 없으면 nullptr 입니다(로더가 거절하고 텍스처는 Unknown 이다). */
        [[nodiscard]] static const DDSFormatRow* findRow( uint32 dxgiFormat )
        {
            const DDSFormatRow* const pEnd = std::end( kArrFormatRow );
            const DDSFormatRow* const pRow = std::lower_bound( std::begin( kArrFormatRow ), pEnd, dxgiFormat, []( const DDSFormatRow& row, uint32 key )
            { return row._size._dxgiFormat < key; } );
            return ( pRow != pEnd && pRow->_size._dxgiFormat == dxgiFormat ) ? pRow : nullptr;
        }

        /** @brief @p format 을 DDS 머리에 적을 번호입니다(그 형식의 맨 앞 줄). 표에 없으면 nullopt 입니다. */
        [[nodiscard]] static optional<uint32> findDXGIFormatOf( RHIFormat format )
        {
            for ( const DDSFormatRow& row : kArrFormatRow )
            {
                if ( format != RHIFormat::Unknown && row._format == format )
                    return row._size._dxgiFormat;
            }
            return nullopt;
        }

        /** @brief 표가 번호 오름차순이고 번호가 겹치지 않는지 봅니다. */
        static constexpr bool isFormatTableSorted()
        {
            for ( size_t index = 1; index < std::size( kArrFormatRow ); ++index )
            {
                if ( kArrFormatRow[index - 1]._size._dxgiFormat >= kArrFormatRow[index]._size._dxgiFormat )
                    return false;
            }
            return true;
        }
    };
    static_assert( DDSFormat::isFormatTableSorted(), "DDSFormat::kArrFormatRow needs DXGI numbers in ascending order without duplicates" );
} // namespace sw
