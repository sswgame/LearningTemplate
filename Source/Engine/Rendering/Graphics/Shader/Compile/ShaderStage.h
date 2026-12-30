/**
 * @file ShaderStage.h
 * @brief 셰이더 스테이지의 열거 · 비트 · 표입니다. RHI 표와 바인딩 레이아웃이 컴파일러(`ShaderCompiler.h`)를 끌지 않고 스테이지를 읽는다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/BitUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @enum ShaderStage
     * @brief 셰이더 파이프라인 스테이지 종류입니다(배열 인덱싱과 컴파일 단위).
     */
    ENUM()
    enum class ShaderStage : uint8
    {
        Vertex,   ///< 버텍스 셰이더 (VS)
        Pixel,    ///< 픽셀/프래그먼트 셰이더 (PS/FS)
        Compute,  ///< 컴퓨트 셰이더 (CS)
        Geometry, ///< 지오메트리 셰이더 (GS)
        Hull,     ///< 헐/테셀레이션 제어 셰이더 (HS/TCS)
        Domain,   ///< 도메인/테셀레이션 평가 셰이더 (DS/TES)
        Count,    // 메시 · 앰플리피케이션 단계는 메시 셰이더 PSO 를 들일 때 표와 함께 더한다
    };

    /**
     * @enum ShaderStageFlag
     * @brief 리소스 바인딩 가시성과 파이프라인 스테이지 조합용 비트 플래그입니다.
     */
    ENUM( Flags )
    enum class ShaderStageFlag : uint8
    {
        None     = 0,
        Vertex   = BitUtil::bit( 0 ),
        Pixel    = BitUtil::bit( 1 ),
        Compute  = BitUtil::bit( 2 ),
        Geometry = BitUtil::bit( 3 ),
        Hull     = BitUtil::bit( 4 ),
        Domain   = BitUtil::bit( 5 ),

        AllGraphics = Vertex | Pixel | Geometry | Hull | Domain,
        All         = AllGraphics | Compute,
    };

    /**
     * @struct ShaderStageInfo
     * @brief 스테이지 하나의 테이블 항목입니다. 축약 태그, 기본 진입점, 컴파일 프로파일(SM5 / SM6)을 담습니다.
     * @details 쿠커의 태그와 기본 진입점, 컴파일러의 프로파일, 바인딩 레이아웃의 비트 변환이 모두 이 테이블을 본다(switch 를
     *          파일마다 두지 않는다). 스테이지를 추가하려면 열거형과 이 테이블에 한 줄씩 더한다. `_pProfileSm5` 가 nullptr 이면
     *          SM5(DXBC, D3D11)에 그 스테이지가 없다는 뜻이다.
     */
    struct ShaderStageInfo
    {
        const utf8* _pTag;        ///< 파일 이름과 로그에 쓰는 축약("vs")
        const utf8* _pEntryPoint; ///< 기본 진입점("VSMain")
        const utf8* _pProfileSm5; ///< DXBC(D3D11) 프로파일("vs_5_0"). 없으면 nullptr
        const utf8* _pProfileSm6; ///< DXIL과 SPIR-V 프로파일("vs_6_6")
        const utf8* _pStageMacro; ///< 컴파일러가 이 단계 컴파일에 넣는 매크로("SW_SHADER_STAGE_VERTEX") — 셰이더가 단계마다 갈리는 길을 한 곳에서 고른다(머티리얼 샘플의 밉 바이어스)

        /** @brief 스테이지의 테이블 항목입니다. `Count` 이상이면 버텍스 항목을 반환합니다(폴백). */
        [[nodiscard]] static const ShaderStageInfo& find( ShaderStage stage ) noexcept;

        /** @brief 스테이지의 가시성 비트입니다. `Count` 이상이면 `None` 입니다. */
        [[nodiscard]] static constexpr ShaderStageFlag toFlag( ShaderStage stage ) noexcept
        {
            return ( stage < ShaderStage::Count ) ? static_cast<ShaderStageFlag>( EnumUtil::bit<uint8>( stage ) ) : ShaderStageFlag::None;
        }

        /** @brief @p entryPoint 가 비어 있으면 스테이지의 기본 진입점(테이블의 `_pEntryPoint`)을 반환합니다. 진입점 기본값은 이 테이블 하나가 정합니다. */
        [[nodiscard]] static string_view resolveEntryPoint( const string_view entryPoint, const ShaderStage stage ) noexcept
        {
            return entryPoint.empty() ? string_view( find( stage )._pEntryPoint ) : entryPoint;
        }
    };

    inline const ShaderStageInfo& ShaderStageInfo::find( ShaderStage stage ) noexcept
    {
        static constexpr auto kArrInfo = EnumArray<ShaderStage, ShaderStageInfo>::makeKeyed( {
            {  ShaderStage::Vertex,   { "vs", "VSMain", "vs_5_0", "vs_6_6", "SW_SHADER_STAGE_VERTEX" }},
            // Vertex
            {   ShaderStage::Pixel,    { "ps", "PSMain", "ps_5_0", "ps_6_6", "SW_SHADER_STAGE_PIXEL" }},
            // Pixel
            { ShaderStage::Compute,  { "cs", "CSMain", "cs_5_0", "cs_6_6", "SW_SHADER_STAGE_COMPUTE" }},
            // Compute
            {ShaderStage::Geometry, { "gs", "GSMain", "gs_5_0", "gs_6_6", "SW_SHADER_STAGE_GEOMETRY" }},
            // Geometry
            {    ShaderStage::Hull,     { "hs", "HSMain", "hs_5_0", "hs_6_6", "SW_SHADER_STAGE_HULL" }},
            // Hull
            {  ShaderStage::Domain,   { "ds", "DSMain", "ds_5_0", "ds_6_6", "SW_SHADER_STAGE_DOMAIN" }},
            // Domain
        } );
        return kArrInfo[( stage < ShaderStage::Count ) ? stage : ShaderStage::Vertex];
    }
} // namespace sw
