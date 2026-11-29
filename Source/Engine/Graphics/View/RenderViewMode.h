/**
 * @file Engine/Graphics/View/RenderViewMode.h
 * @brief 뷰의 보기 모드(`RenderViewMode`)와 그 표입니다 — 값과 이름 · define 뿐이라 RHI · 머티리얼 형식을 읽지 않는 에디터 확장 플러그인 · 툴바도 읽습니다.
 */
#pragma once
#include "Core/Container/EnumArray.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @enum RenderViewMode
     * @brief 씬 지오메트리를 어떻게 보여 줄지 정합니다. 에디터 씬 뷰 툴바의 보기 모드입니다.
     * @details 렌더 상태(채우기, 블렌드, 깊이)와 셰이더 퍼뮤테이션(조명 항)을 함께 가르는 값이라 어느 한쪽에만 둘 수 없다.
     *          뷰마다 갖는 설정(`RenderViewSettings::_viewMode`)이고, 배치 PSO 를 고를 때 머티리얼 퍼뮤테이션과 같은 단계에서 적용된다.
     *          그래서 와이어프레임이 머티리얼 변형을 잃지 않는다. 언리얼 뷰포트(뷰 패밀리)마다의 View Mode, 유니티 Scene 뷰의 Draw Mode 와 같다.
     * @note 에디터 전용이 아니다. 헤드리스에서도 `-gv_viewMode=<이름>`(예: `Wireframe`)으로 주 출력의 모드를 골라 스크린샷으로 검증한다. 리플렉션 enum 이라
     *       이름으로 고르고 숫자는 받지 않는다. `Count` 는 개수 표식이라 모드가 아니다(`RenderViewModeInfo::isValidMode` 가 거른다).
     */
    ENUM()
    enum class RenderViewMode : uint8
    {
        Lit          ENUMERATOR( DisplayName = "Lit" ) = 0,       ///< 조명과 그림자를 모두 계산한 기본 화면
        Unlit        ENUMERATOR( DisplayName = "Unlit" ),         ///< 알베도만 보인다. 조명 항이 셰이더에서 컴파일 아웃된다.
        Wireframe    ENUMERATOR( DisplayName = "Wireframe" ),     ///< 삼각형 외곽선만 보인다(FillMode::Wireframe).
        Normals      ENUMERATOR( DisplayName = "Normals" ),       ///< 월드 노멀을 색으로 보인다(0.5 + 0.5 n).
        Depth        ENUMERATOR( DisplayName = "Depth" ),         ///< 카메라에서의 거리(뷰 공간 깊이)를 보이며 `kViewModeDepthRange` 에서 흰색이 된다.
        Overdraw     ENUMERATOR( DisplayName = "Overdraw" ),      ///< 겹쳐 그린 횟수를 보인다. 단색을 깊이 쓰기 없이 더한다(유니티 Overdraw).
        LightingOnly ENUMERATOR( DisplayName = "Lighting Only" ), ///< 알베도를 회색 하나로 바꾸고 조명만 보인다(언리얼 Lighting Only). 빛 · 그림자 배치를 텍스처 없이 본다.
        Roughness    ENUMERATOR( DisplayName = "Roughness" ),     ///< 표면의 거칠기를 회색으로 보인다(언리얼 Buffer Visualization Roughness). PBR 칸이 없는 셰이더는 자기 정의값(셰이더의 kSurfaceRoughness)을 보인다.
        Metallic     ENUMERATOR( DisplayName = "Metallic" ),      ///< 표면의 금속도를 회색으로 보인다(언리얼 Buffer Visualization Metallic). PBR 칸이 없는 셰이더는 자기 정의값(셰이더의 kSurfaceMetallic)을 보인다.
        Mipmaps      ENUMERATOR( DisplayName = "Mipmaps" ),       ///< 머티리얼 텍스처를 읽는 밉 단계를 색으로 보인다(유니티 Scene 뷰 Mipmaps). 확대는 파랑, 밉 0 초록, 1 노랑, 2 주황, 3 이상 빨강.
        /**
         * @brief 픽셀마다 조명 식이 도는 라이트 수(라이트 그리드의 전역 구간 + 그 클러스터 목록)를 색 띠로 보인다(언리얼 Light Complexity, 유니티 Forward+ 디버그 보기).
         * @details 0 은 검정, 그 뒤로 파랑 · 초록 · 노랑 · 빨강(binding.hlsli kViewModeLightComplexityMax 이상)이다. 그리드가 없으면(gv_lightCulling=None) 목록 전체의 수다.
         *          G버퍼가 표면에서 셈하므로 디퍼드 조명 패스에 보기 모드 변형이 필요 없다.
         */
        LightComplexity ENUMERATOR( DisplayName = "Light Complexity" ),
        /**
         * @brief Lit 으로 그린 위에 같은 배치의 삼각형 외곽선을 단색으로 겹친다(언리얼 Lighting + Wireframe, 유니티 Shaded Wireframe).
         * @details 지오메트리 패스가 배치를 두 번 그린다 — Lit PSO 로 한 번, 이 모드의 PSO(와이어프레임 채우기 · 깊이 바이어스 · 깊이 쓰기 끔 · 단색 define)로 한 번.
         *          G버퍼에는 선을 셰이딩 모델 Unlit 으로 적어 디퍼드 조명 패스가 그대로 낸다.
         */
        ShadedWireframe ENUMERATOR( DisplayName = "Shaded Wireframe" ),
        /**
         * @brief 그리는 인스턴스의 LOD 단계를 색으로 보인다(언리얼 Visualize LOD Coloration, 유니티 Scene 뷰 LOD 색). 0 초록 · 1 연두 · 2 노랑 · 3 주황 · 4 빨강 · 5 보라 · 6 파랑 · 7 청록이다.
         * @details 컬링이 가시 목록 항목에 쓴 단계 번호(`gpu_cull.hlsl`)를 정점 단계가 픽셀로 넘긴다(binding.hlsli `SW_LODDEBUG_*`). 머티리얼 셰이더 경로의 메시만 읽고 그 밖의 셰이더는 회색이다.
         */
        LODLevel ENUMERATOR( DisplayName = "LOD Level" ),
        /**
         * @brief LOD 크로스페이드의 디더 코드를 색으로 보인다 — 전환 없음은 어두운 회색, 새 단계는 초록 · 직전 단계는 빨강이고 진행이 클수록 밝다(상보 디더라 두 색이 겹치지도 비지도 않으면 맞다).
         * @details 가시 항목의 위쪽 5비트(`Appearance::computeLODFadeAppearance` 가 읽는 값)를 보인다. 읽는 경로는 `LODLevel` 과 같다.
         */
        LODFadeCode ENUMERATOR( DisplayName = "LOD Fade Code" ),
        /**
         * @brief 화면 마커(`gv_uiMarkerGpuProjection`)가 GPUScene 인스턴스 칸을 가졌는지를 마커 위젯의 색조로 보인다 — 칸이 있으면 초록, 없으면(월드 점을 게임 스레드가 보낸다) 빨강, 칸이 인스턴스 버퍼 밖이면 자홍이다.
         * @details 장면 지오메트리는 Lit 그대로 그린다(셰이더 define 이 없다). 마커 투영 컴퓨트가 앵커의 네 번째 값에 코드를 쓰고(canvas_marker.hlsl) 캔버스 셰이더가 그 위젯을 칠한다(canvas.hlsl). 주 출력 모드만 본다.
         */
        MarkerSlots ENUMERATOR( DisplayName = "Marker Slots" ),
        /**
         * @brief 표면이 어느 셰이딩 경로로 그려졌는지 색으로 보인다 — 디퍼드 G버퍼 조명(파랑) · G버퍼 조명 없음(청회색) · 포워드 전용(주황, `MATERIAL_FORWARD_ONLY`) ·
         *        반투명(보라) · 포워드 파이프라인(초록) · 포워드 조명 없음(짙은 초록). 언리얼 Buffer Visualization 의 Shading Model 과 같은 자리다.
         * @details 디퍼드에서 기본 PBR 머티리얼이 실수로 포워드 전용으로 분류되면(디퍼드 · 타일 라이트 이득을 잃는다) 주황으로 드러난다. 색은 binding_output.hlsli `ViewMode::computeShadingPathColor`.
         */
        ShadingPath ENUMERATOR( DisplayName = "Shading Path" ),
        /**
         * @brief 표면이 읽는 방향광 그림자 캐스케이드를 색으로 보인다 — 0 빨강 · 1 초록 · 2 파랑 · 3 노랑, 그림자 거리 밖은 회색이다(언리얼 Visualize Shadow Cascades).
         * @details 그림자 읽기와 같은 고르기(binding_output.hlsli `ShadowCascade::select`)라 분할 거리 · 섞는 폭을 조절할 때 경계가 그대로 보인다. 색은 `ViewMode::computeShadowCascadeColor`.
         */
        ShadowCascades ENUMERATOR( DisplayName = "Shadow Cascades" ),
        /// 표면의 알베도를 조명 · 후처리 · 톤맵 없이 보인다(언리얼 Buffer Visualization BaseColor). Unlit 은 같은 알베도를 톤맵까지 거친 그림이다.
        BaseColor ENUMERATOR( DisplayName = "Base Color" ),
        /**
         * @brief 화면 공간 가림(SSAO · GTAO 결과, 역할 AmbientOcclusion)을 회색으로 보인다(언리얼 Buffer Visualization AmbientOcclusion). 합성 패스가 가림을 읽지 않는 파이프라인에서는 고를 수 없고, 가림을 끈 품질은 흰색이다.
         * @details 이 줄부터 넷은 화면 버퍼 값이라 셰이더 define 이 없다. 장면은 Lit 그대로 그리고 톤맵하는 패스가 출력만 바꾼다(`RenderViewModeInfo::_screenBuffer`).
         */
        AmbientOcclusion ENUMERATOR( DisplayName = "Ambient Occlusion" ),
        /// 화면 속도(역할 Velocity)를 색으로 보인다. 멈춘 곳은 회색, 빨강 축이 가로, 초록 축이 세로 움직임이다(언리얼 Buffer Visualization Velocity).
        Velocity ENUMERATOR( DisplayName = "Velocity" ),
        /// 톤맵 앞의 HDR 장면 색을 노출 · 톤맵 없이 [0,1] 로 잘라 보인다(언리얼 Buffer Visualization PreTonemapHDRColor).
        PreTonemapHDRColor ENUMERATOR( DisplayName = "Pre-Tonemap HDR Color" ),
        /**
         * @brief 노출을 건 휘도를 중간 회색(0.18) 기준 EV 띠 색으로 보인다(유니티 HDRP Exposure 디버그의 False Color, 언리얼 Visualize HDR 자리).
         * @details -6 EV 이하 보라, -4 파랑, -2 청록, 0 회색, +2 초록, +4 노랑, +6 이상 빨강. 자동 노출 · 노출 보정을 조절할 때 장면이 어느 범위에 몰렸는지 본다.
         */
        ExposureFalseColor ENUMERATOR( DisplayName = "Exposure False Color" ),

        Count
    };

    /**
     * @enum RenderViewScreenBuffer
     * @brief 톤맵하는 패스(Tonemap 또는 후처리 체인 Present)가 출력 대신 보일 화면 버퍼입니다. 값은 셰이더 상수 그대로다(PassCB `g_DisplayOutput.w`, post_grade.hlsli kScreenBuffer*).
     * @details 표면 define 으로 못 보이는 값(가림 · 속도 · 톤맵 앞 색 · 노출)을 한 자리에서 고른다. 언리얼도 Buffer Visualization 을 톤매퍼 자리 한 패스에서 합성한다.
     */
    enum class RenderViewScreenBuffer : uint8
    {
        None = 0,
        AmbientOcclusion,
        Velocity,
        PreTonemapHDRColor,
        ExposureFalseColor,
    };

    /**
     * @enum RenderViewModePass
     * @brief 보기 모드가 파이프라인에 요구하는 패스입니다. 그 패스가 없는 파이프라인에서는 모드를 고를 수 없다(`RenderPipelineAsset::supportsViewMode`). 언리얼이 지원하지 않는 버퍼 보기를 메뉴에서 끄는 것과 같다.
     */
    enum class RenderViewModePass : uint8
    {
        Any,          ///< 장면 지오메트리 패스만으로 보인다(표면 define · PSO 조정).
        ScreenBuffer, ///< 화면 버퍼를 합성하는 패스(`RenderGraphPassDesc::supportsScreenBufferView`). 톤맵 패스이거나 톤맵 없이 표시 부호화만 하는 Present 다.
        Tonemap,      ///< 노출을 거는 톤맵 패스(`RenderGraphPassDesc::usesTonemap`). 표시 부호화만 하는 Present 는 노출을 걸지 않으므로 맞지 않는다.
    };

    /** @brief 보기 모드 하나의 테이블 항목입니다. 셰이더 define, PSO 조정, 후처리, 이름이 한 항목에 들어 있습니다. */
    struct RenderViewModeInfo
    {
        const utf8* _pName;
        const utf8* _pShaderDefine;    ///< nullptr 이면 셰이더를 바꾸지 않는다(Lit, Wireframe). `.hlsl` 의 `#if defined(...)` 와 이름이 같아야 한다.
        bool        _bWireframe;       ///< 채우기 모드를 와이어프레임으로 하고 컬링을 끈다.
        bool        _bAdditiveNoDepth; ///< Overdraw 용이다. 더하기 블렌드(알파 0 의 프리멀티플라이), 깊이 쓰기 끔(클리어 값 1이 남아 모든 면이 통과), 컬링 끔
        bool        _bShowsBuffer;     ///< 표면 값을 그대로 보인다(Normals, Depth, Overdraw). 후처리, 톤맵, 외곽선 껍질을 건너뛴다.
        /**
         * @brief 겹침 모드다(ShadedWireframe). 배치를 Lit PSO 로 먼저 그리고, 이 모드의 PSO 로 한 번 더 그린다.
         * @details 이 모드의 PSO 는 깊이 쓰기를 끄고 카메라 쪽 깊이 바이어스를 걸어(`FramePSOManager.cpp` applyViewModeToDesc) 같은 삼각형 위에서 선이 LessEqual 을 통과한다.
         */
        bool _bOverlay;
        /// 톤맵하는 패스가 출력 대신 보일 화면 버퍼입니다. None 이 아니면 가림 · 자동 노출 패스가 돌아야 해서 `_bShowsBuffer` 는 false 로 둔다.
        RenderViewScreenBuffer _screenBuffer{ RenderViewScreenBuffer::None };
        /// 파이프라인에 있어야 하는 패스입니다.
        RenderViewModePass _requiredPass{ RenderViewModePass::Any };
        /// `_requiredPass` 가 입력으로 선언해야 하는 첨부 역할입니다(Invalid 면 따지지 않는다). 걸리지 않은 가림 · 속도는 흰색 · 회색으로 나와 Lit 과 구별되지 않는다.
        EngineTextureRole _requiredInput{ EngineTextureRole::Invalid };

        /** @brief 정수가 보기 모드 번호(0 .. Count - 1)인지 봅니다. 번호로 들어온 값(`Count` 표식, 에디터 · 콘솔이 넣은 `gv_viewMode`)은 이것으로 거른 뒤에만 `RenderViewMode` 로 바꿉니다. */
        [[nodiscard]] static bool isValidMode( int32 value );

        /**
         * @brief 보기 모드의 테이블 항목을 반환합니다.
         * @details 범위 밖 값을 Lit 으로 바꾸지 않는다. 들어오는 곳(`isValidMode`, `FrameRenderer::setViewMode`)이 거르므로 여기 닿으면 결함이다.
         */
        [[nodiscard]] static const RenderViewModeInfo& find( RenderViewMode viewMode );

        /**
         * @brief 배치 PSO 를 고르는 데 쓰는 보기 모드입니다. 셰이더 define 도 채우기 · 블렌드 변경도 없는 모드(`MarkerSlots`)는 Lit 과 같은 PSO 이므로 Lit 으로 접습니다.
         * @details 접지 않으면 같은 PSO 를 키만 달리해 하나 더 만든다(`FrameRenderer::collectFrameViewModeMask` · `FramePSOManager::findBatchPSORow` 가 이 값으로 키를 만든다).
         */
        [[nodiscard]] static RenderViewMode getPipelineMode( RenderViewMode viewMode );
    };

    /** @brief 보기 모드 테이블입니다. 쿠커, PSO 변형, 툴바, 로그가 모두 이것을 읽습니다. 항목 순서가 열거값입니다. */
    inline constexpr auto kArrRenderViewModeInfo = makeKeyedEnumTable<RenderViewMode, RenderViewModeInfo>( {
        {               RenderViewMode::Lit,                                                                                                                               { "Lit", nullptr, false, false, false, false }},
        {             RenderViewMode::Unlit,                                                                                                               { "Unlit", "SW_VIEWMODE_UNLIT=1", false, false, false, false }},
        {         RenderViewMode::Wireframe,                                                                                                                          { "Wireframe", nullptr, true, false, false, false }},
        {           RenderViewMode::Normals,                                                                                                            { "Normals", "SW_VIEWMODE_NORMALS=1", false, false, true, false }},
        {             RenderViewMode::Depth,                                                                                                                { "Depth", "SW_VIEWMODE_DEPTH=1", false, false, true, false }},
        {          RenderViewMode::Overdraw,                                                                                                           { "Overdraw", "SW_VIEWMODE_OVERDRAW=1", false, true, true, false }},
        {      RenderViewMode::LightingOnly,                                                                                                 { "LightingOnly", "SW_VIEWMODE_LIGHTINGONLY=1", false, false, false, false }},
        {         RenderViewMode::Roughness,                                                                                                        { "Roughness", "SW_VIEWMODE_ROUGHNESS=1", false, false, true, false }},
        {          RenderViewMode::Metallic,                                                                                                          { "Metallic", "SW_VIEWMODE_METALLIC=1", false, false, true, false }},
        {           RenderViewMode::Mipmaps,                                                                                                            { "Mipmaps", "SW_VIEWMODE_MIPMAPS=1", false, false, true, false }},
        {   RenderViewMode::LightComplexity,                                                                                            { "LightComplexity", "SW_VIEWMODE_LIGHTCOMPLEXITY=1", false, false, true, false }},
        {   RenderViewMode::ShadedWireframe,                                                                                                 { "ShadedWireframe", "SW_VIEWMODE_WIREOVERLAY=1", true, false, false, true }},
        {          RenderViewMode::LODLevel,                                                                                                          { "LODLevel", "SW_VIEWMODE_LODLEVEL=1", false, false, true, false }},
        {       RenderViewMode::LODFadeCode,                                                                                                        { "LODFadeCode", "SW_VIEWMODE_LODFADE=1", false, false, true, false }},
        {       RenderViewMode::MarkerSlots,                                                                                                                       { "MarkerSlots", nullptr, false, false, false, false }},
        {       RenderViewMode::ShadingPath,                                                                                                    { "ShadingPath", "SW_VIEWMODE_SHADINGPATH=1", false, false, true, false }},
        {    RenderViewMode::ShadowCascades,                                                                                               { "ShadowCascades", "SW_VIEWMODE_SHADOWCASCADE=1", false, false, true, false }},
        {         RenderViewMode::BaseColor,                                                                                                        { "BaseColor", "SW_VIEWMODE_BASECOLOR=1", false, false, true, false }},
        {  RenderViewMode::AmbientOcclusion, { "AmbientOcclusion", nullptr, false, false, false, false, RenderViewScreenBuffer::AmbientOcclusion, RenderViewModePass::ScreenBuffer, EngineTextureRole::AmbientOcclusion }},
        {          RenderViewMode::Velocity,                         { "Velocity", nullptr, false, false, false, false, RenderViewScreenBuffer::Velocity, RenderViewModePass::ScreenBuffer, EngineTextureRole::Velocity }},
        {RenderViewMode::PreTonemapHDRColor,                                  { "PreTonemapHDRColor", nullptr, false, false, false, false, RenderViewScreenBuffer::PreTonemapHDRColor, RenderViewModePass::ScreenBuffer }},
        {RenderViewMode::ExposureFalseColor,                                       { "ExposureFalseColor", nullptr, false, false, false, false, RenderViewScreenBuffer::ExposureFalseColor, RenderViewModePass::Tonemap }},
    } ); // 보기 모드를 늘리고 줄을 잊거나 순서를 틀리면 makeKeyedEnumTable 이 컴파일을 멈춘다

    // 표가 줄 형식 뒤에 있어 정적 함수 몸통은 표 뒤에 둔다.
    inline bool RenderViewModeInfo::isValidMode( int32 value )
    {
        return value >= 0 && value < static_cast<int32>( RenderViewMode::Count );
    }

    inline const RenderViewModeInfo& RenderViewModeInfo::find( RenderViewMode viewMode )
    {
        SW_ASSERT( viewMode < RenderViewMode::Count );
        return kArrRenderViewModeInfo[viewMode];
    }

    inline RenderViewMode RenderViewModeInfo::getPipelineMode( RenderViewMode viewMode )
    {
        const RenderViewModeInfo& info               = find( viewMode );
        const bool                bSamePipelineAsLit = info._pShaderDefine == nullptr && info._bWireframe == false && info._bAdditiveNoDepth == false && info._bOverlay == false;
        return bSamePipelineAsLit ? RenderViewMode::Lit : viewMode;
    }

} // namespace sw
