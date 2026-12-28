/**
 * @file ShaderCookRequestCollector.h
 * @brief 무엇을 쿠킹할지 정합니다. 파이프라인 XML 과 머티리얼을 훑어 (셰이더 · 진입점 · define) 요청 목록을 만듭니다.
 * @details 쿠킹하는 일(`ShaderBatchCooker` · `Shader/Compile/ShaderCooker`)과 나누는 이유는 입력이 다르기 때문입니다. 여기 입력은 에셋(파이프라인 · 머티리얼)이고
 *          저쪽 입력은 요청 목록입니다(언리얼도 머티리얼 · 버텍스 팩토리가 셰이더 맵을 정하고 컴파일 관리자는 받은 작업만 돈다).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @enum ShaderRequestUse @brief 모은 셰이더 요청을 쓰는 곳입니다. */
    ENUM()
    enum class ShaderRequestUse : uint8
    {
        Shipping,    ///< 배포본 — 보기 모드를 곱하지 않는다(쿠킹본 실행은 셰이더를 바꾸는 보기 모드를 받지 않는다, `FrameRenderer::supportsViewMode`). 메시지 변형과 편집기 셰이더도 없다
        Development, ///< 개발 실행(시나리오 · 테스트 · 게임) — 배포 요청에 더해 보기 모드를 엔진 기본 머티리얼에만 곱하고, 기본 셰이더의 메시지 변형과 코드만 아는 셰이더를 더한다
    };

    /**
     * @struct ShaderCookRequestCollector
     * @brief 콘텐츠 트리가 쿠킹해야 할 셰이더 요청을 모읍니다. `ShaderBatchCooker::cookAllShaders` 가 부릅니다.
     */
    struct ShaderCookRequestCollector
    {
        /**
         * @brief 이 콘텐츠 트리가 쿠킹해야 할 요청을 모두 모읍니다(파이프라인 XML + 머티리얼).
         * @details 런타임이 만드는 퍼뮤테이션과 여기서 만드는 요청이 어긋나면 Shipping 이 매니페스트 미스로
         *          떨어집니다. 그래서 define 을 합치는 규칙과 패스 기본 셰이더를 고르는 규칙이 런타임과 같은 코드
         *          (`RenderPassTypeInfo` 테이블, `RenderPassTypeInfo::selectShader`, `FrameRendererUtil`)를 봅니다. 그것이 이 함수가 렌더러 층에 있는 이유입니다.
         * @param use 요청을 쓰는 곳입니다. 훑는 에셋과 define 규칙은 같고 곱하는 축만 다르다.
         * @return 엔진 기본 에셋(`EngineDefaultAssets`)을 읽지 못하면 false 입니다. 엔진 셰이더 경로가 그 데이터에만 있기 때문입니다.
         */
        [[nodiscard]] static bool collectAllRequests( const AbsolutePath& rootDir, vector<ShaderCookRequest>& outRequests, ShaderRequestUse use = ShaderRequestUse::Shipping );
    };
} // namespace sw
