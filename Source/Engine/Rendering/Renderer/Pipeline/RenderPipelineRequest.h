/**
 * @file RenderPipelineRequest.h
 * @brief 그릴 파이프라인을 고르고 읽는 쪽(게임 스레드)이 렌더러에 넘기는 값입니다 — 경로와 읽은 판.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    class RenderPipelineAsset;
    enum class RenderPipelineFeature : uint8;

    /**
     * @struct RenderPipelineRequest
     * @brief 다 읽은 파이프라인 하나입니다. 게임 스레드의 엔진 코드가 골라 읽어(`FrameRendererSubsystem` · `SceneCapture`) 렌더러에 넘깁니다.
     * @details 렌더러는 렌더 스레드에서도 파이프라인을 바꾸고(실행 중 변수 변경) 새로 선다(화면 밖 렌더러) — 경로가 아니라 읽은 것을 받으므로 렌더 스레드가 파일을 열 길이 없다
     *          (유니티가 `RenderPipelineAsset` 을 메인 스레드에서 올려 렌더러에 넘기는 것과 같다).
     */
    struct RenderPipelineRequest
    {
        /** @brief 파이프라인 @p path 를 읽습니다(파일을 연다 — 렌더 스레드에서 부르지 않는다). 읽지 못하면 `_asset` 이 비고 이유는 로그에 남는다. */
        [[nodiscard]] SW_API static RenderPipelineRequest load( string_view path );

        /** @brief 그릴 파이프라인을 고르는 입력입니다(게임 스레드가 변수 · 설정에서 뜬다). */
        struct Choice
        {
            string_view                       _commandLinePath{};      ///< `-gv_renderPipeline` — 이 파일 그대로 그린다(요구 기능을 보지 않는 측정 · 검증 스위치)
            string_view                       _deferredPath{};         ///< 엔진 기본 디퍼드 — `_bDeferred` 면 계열이 이 파일 하나다
            vector<string_view>               _listFamilyPath{};       ///< 엔진 렌더 설정의 계열(`RenderSettings::_listRenderPipeline`, 플랫폼 · 품질 단계)
            string_view                       _defaultPath{};          ///< 계열의 기본 파일(`RenderSettings::_defaultRenderPipeline`)이고 계열에서 먼저 본다
            span<const RenderPipelineFeature> _listRequiredFeature{};  ///< 팩이 요구한 기능(`PackEngineSettings::_listRequiredRenderFeature`)
            bool                              _bDeferred{ false };     ///< `-gv_deferredShading`
            bool                              _bCompactColor{ false }; ///< `-gv_compactColorBuffers`(사용자 설정) — 고른 파일의 좁은 색 형식 판을 그린다
        };
        /**
         * @brief 계열에서 요구 기능을 모두 받는 파일을 기본 파일, 그다음 목록 차례로 찾아 읽습니다(파일을 연다 — 렌더 스레드에서 부르지 않는다). 명령줄 파일이 있으면 그것을 그대로 읽습니다.
         * @details 받는 파일이 없거나 계열이 비면 오류를 남기고 `_asset` 이 빈 판입니다(렌더러가 서지 않는다 — 기능을 빼고 그리지 않는다). 읽지 못한 계열 파일은 그 오류로 멈춘다.
         *          언리얼은 r.DBuffer 가 깊이 프리패스를 켜고 플랫폼 DeviceProfile 이 렌더러를 고르며, 유니티 URP 는 Quality 단계의 Pipeline Asset 이 Renderer 목록을 든다 — 이 둘을 계열 × 요구로 합친 꼴이다.
         */
        [[nodiscard]] SW_API static RenderPipelineRequest choose( const Choice& choice );

        string                                _path{};  ///< 파이프라인 XML(비면 "정하지 않음" — 화면 밖 렌더러는 주 렌더러의 것을 쓴다)
        shared_ptr<const RenderPipelineAsset> _asset{}; ///< 읽은 파이프라인(읽지 못했으면 비어 있다)

        /** @brief 같은 판인지 봅니다. 같은 경로를 다시 읽은 판(핫 리로드)은 다른 판이다. 렌더러가 다시 지을지 · 화면 밖 렌더러를 함께 쓸지는 이것 하나로 정한다. */
        [[nodiscard]] bool isSameAs( const RenderPipelineRequest& other ) const { return _path == other._path && _asset == other._asset; }
    };
} // namespace sw
