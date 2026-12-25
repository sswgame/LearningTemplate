/**
 * @file DXGIFormatRow.h
 * @brief RHIFormat 에서 DXGI_FORMAT 으로의 변환입니다(DX11, DX12 공유).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIVertexAttributeFormat.h"

#if defined( SW_PLATFORM_WINDOWS )

namespace sw
{
    /** @brief RHIFormat 하나의 DXGI 값입니다. D3D 에 없는 형식(ASTC · ETC2 · EAC)과 `Unknown` 은 DXGI_FORMAT_UNKNOWN 이다 — `supportsTextureFormat` 이 거짓이라 쿠킹 변형을 고르지 않는다. */
    struct DXGIFormatRow
    {
        DXGI_FORMAT _dxgiFormat;

        /** @brief RHIFormat 을 DXGI_FORMAT 으로 변환합니다. 범위 밖 값이면 assert 뒤 DXGI_FORMAT_UNKNOWN 을 반환합니다. */
        [[nodiscard]] static DXGI_FORMAT toNative( RHIFormat format );

        /**
         * @brief DXGI_FORMAT 을 RHIFormat 으로 되돌립니다. 대응이 없으면(typeless 등) Unknown 입니다.
         * @details 같은 표를 거꾸로 훑습니다. 텍스처 업로드 · 되읽기 때만 불러 표 스물몇 줄이면 충분합니다.
         */
        [[nodiscard]] static RHIFormat fromNative( DXGI_FORMAT format );
    };

    inline constexpr auto kArrDXGIFormatRow = EnumArray<RHIFormat, DXGIFormatRow>::makeKeyed( {
        {       RHIFormat::R8G8B8A8_UNORM,      { DXGI_FORMAT_R8G8B8A8_UNORM }},
        {       RHIFormat::B8G8R8A8_UNORM,      { DXGI_FORMAT_B8G8R8A8_UNORM }},
        {   RHIFormat::R16G16B16A16_FLOAT,  { DXGI_FORMAT_R16G16B16A16_FLOAT }},
        {    RHIFormat::D24_UNORM_S8_UINT,   { DXGI_FORMAT_D24_UNORM_S8_UINT }},
        {      RHIFormat::R32G32B32_FLOAT,     { DXGI_FORMAT_R32G32B32_FLOAT }},
        {         RHIFormat::R32G32_FLOAT,        { DXGI_FORMAT_R32G32_FLOAT }},
        {            RHIFormat::R32_FLOAT,           { DXGI_FORMAT_R32_FLOAT }},
        {              RHIFormat::Unknown,             { DXGI_FORMAT_UNKNOWN }},
        {            RHIFormat::BC1_UNORM,           { DXGI_FORMAT_BC1_UNORM }},
        {            RHIFormat::BC2_UNORM,           { DXGI_FORMAT_BC2_UNORM }},
        {            RHIFormat::BC3_UNORM,           { DXGI_FORMAT_BC3_UNORM }},
        {            RHIFormat::BC4_UNORM,           { DXGI_FORMAT_BC4_UNORM }},
        {            RHIFormat::BC5_UNORM,           { DXGI_FORMAT_BC5_UNORM }},
        {            RHIFormat::BC7_UNORM,           { DXGI_FORMAT_BC7_UNORM }},
        {            RHIFormat::BC6H_UF16,           { DXGI_FORMAT_BC6H_UF16 }},
        {             RHIFormat::R8_UNORM,            { DXGI_FORMAT_R8_UNORM }},
        {         RHIFormat::R16G16_SNORM,        { DXGI_FORMAT_R16G16_SNORM }},
        {       RHIFormat::ASTC_4x4_UNORM,             { DXGI_FORMAT_UNKNOWN }},
        {     RHIFormat::ETC2_RGBA8_UNORM,             { DXGI_FORMAT_UNKNOWN }},
        {        RHIFormat::EAC_R11_UNORM,             { DXGI_FORMAT_UNKNOWN }},
        {       RHIFormat::EAC_RG11_UNORM,             { DXGI_FORMAT_UNKNOWN }},
        {   RHIFormat::R32G32B32A32_FLOAT,  { DXGI_FORMAT_R32G32B32A32_FLOAT }},
        {         RHIFormat::R16G16_FLOAT,        { DXGI_FORMAT_R16G16_FLOAT }},
        {    RHIFormat::R10G10B10A2_UNORM,   { DXGI_FORMAT_R10G10B10A2_UNORM }},
        // sRGB 짝은 자원과 SRV 를 같은 _SRGB 형식으로 만든다(typeless 를 거치지 않는다). 렌더 타깃 · UAV 로 만들지 않는 형식이라 뷰 형식을 따로 고를 일이 없다.
        {  RHIFormat::R8G8B8A8_UNORM_SRGB, { DXGI_FORMAT_R8G8B8A8_UNORM_SRGB }},
        {  RHIFormat::B8G8R8A8_UNORM_SRGB, { DXGI_FORMAT_B8G8R8A8_UNORM_SRGB }},
        {       RHIFormat::BC1_UNORM_SRGB,      { DXGI_FORMAT_BC1_UNORM_SRGB }},
        {       RHIFormat::BC2_UNORM_SRGB,      { DXGI_FORMAT_BC2_UNORM_SRGB }},
        {       RHIFormat::BC3_UNORM_SRGB,      { DXGI_FORMAT_BC3_UNORM_SRGB }},
        {       RHIFormat::BC7_UNORM_SRGB,      { DXGI_FORMAT_BC7_UNORM_SRGB }},
        {  RHIFormat::ASTC_4x4_UNORM_SRGB,             { DXGI_FORMAT_UNKNOWN }},
        {RHIFormat::ETC2_RGBA8_UNORM_SRGB,             { DXGI_FORMAT_UNKNOWN }},
    } );
    static_assert( RHIFormatInfo::isEverySRGBRowDistinct( kArrDXGIFormatRow, &DXGIFormatRow::_dxgiFormat, DXGI_FORMAT_UNKNOWN ), "kArrDXGIFormatRow: an sRGB row reuses its linear DXGI format" );

    // 표가 줄 형식 뒤에 있어 정적 함수 몸통은 표 뒤에 둔다.
    inline DXGI_FORMAT DXGIFormatRow::toNative( RHIFormat format )
    {
        if ( format < RHIFormat::Count )
            return kArrDXGIFormatRow[format]._dxgiFormat;
        SW_LOG_ASSERT( false, "Unsupported RHIFormat: %#", static_cast<uint32>( format ) );
        return DXGI_FORMAT_UNKNOWN;
    }

    /**
     * @brief 정점 속성 하나가 쓸 DXGI 포맷을 정합니다(DX11, DX12 공유).
     * @details 입력 레이아웃은 공용 테이블(`constant::render::MeshVertexTable::getMeshVertexAttributes`)에서 만들고, 그 테이블의 한 항목을
     *          DXGI 포맷으로 옮기는 판단은 두 백엔드가 이 표 하나를 씁니다. 형식을 더하고 줄을 잊으면 `EnumArray::makeKeyed` 이 컴파일을 멈춘다.
     */
    inline constexpr auto kArrDXGIVertexFormat = EnumArray<RHIVertexAttributeFormat, DXGI_FORMAT>::makeKeyed( {
        {  RHIVertexAttributeFormat::Float2,       DXGI_FORMAT_R32G32_FLOAT},
        {  RHIVertexAttributeFormat::Float3,    DXGI_FORMAT_R32G32B32_FLOAT},
        {  RHIVertexAttributeFormat::Float4, DXGI_FORMAT_R32G32B32A32_FLOAT},
        {   RHIVertexAttributeFormat::Uint1,           DXGI_FORMAT_R32_UINT},
        {RHIVertexAttributeFormat::Snorm8x4,     DXGI_FORMAT_R8G8B8A8_SNORM},
        {   RHIVertexAttributeFormat::Half4, DXGI_FORMAT_R16G16B16A16_FLOAT},
    } );

    inline DXGI_FORMAT toDXGIVertexFormat( const RHIVertexAttribute& attribute )
    {
        return kArrDXGIVertexFormat[attribute._format];
    }

    /**
     * @brief 메시 정점 형식의 공용 테이블에서 셰이더가 읽는 속성(@p consumedMask)만 골라 입력 요소를 채우고 그 수를 반환합니다(DX11, DX12 공유).
     * @details D3D11 · D3D12 의 입력 요소 구조는 칸이 같고 분류 값만 제 enum 이다 — 정점 · 인스턴스 분류 값을 받아 한 몸으로 채운다.
     */
    template <auto kPerVertexClass, auto kPerInstanceClass, typename TElement>
    uint32 fillDXGIInputElements( MeshVertexFormat format, uint32 consumedMask, TElement ( &outArrElement )[constant::render::kVertexAttributeCount] )
    {
        const RHIVertexAttribute* const pAttributeTable = constant::render::MeshVertexTable::getMeshVertexAttributes( format );
        uint32                          elementCount{ 0 };
        for ( uint32 attributeIndex = 0; attributeIndex < constant::render::kVertexAttributeCount; ++attributeIndex )
        {
            if ( ( consumedMask & ( 1u << attributeIndex ) ) == 0 )
                continue;
            const RHIVertexAttribute& attribute = pAttributeTable[attributeIndex];
            const bool                bInstance = attribute._bPerInstance != SW_FALSE;
            TElement&                 element   = outArrElement[elementCount++];
            element.SemanticName                = attribute._pSemanticName;
            element.Format                      = toDXGIVertexFormat( attribute );
            element.AlignedByteOffset           = attribute._byteOffset;
            element.InputSlot                   = attribute._inputSlot;
            element.InputSlotClass              = bInstance ? kPerInstanceClass : kPerVertexClass;
            element.InstanceDataStepRate        = bInstance ? 1u : 0u;
        }
        return elementCount;
    }

    inline RHIFormat DXGIFormatRow::fromNative( DXGI_FORMAT format )
    {
        if ( format == DXGI_FORMAT_UNKNOWN )
            return RHIFormat::Unknown; // D3D 에 없는 형식(ASTC · ETC2 · EAC)의 칸도 UNKNOWN 이다
        return RHIFormatInfo::findOfNative( kArrDXGIFormatRow, &DXGIFormatRow::_dxgiFormat, format ).value_or( RHIFormat::Unknown );
    }
} // namespace sw

#endif
