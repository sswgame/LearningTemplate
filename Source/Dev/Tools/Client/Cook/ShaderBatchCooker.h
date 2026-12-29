/**
 * @file ShaderBatchCooker.h
 * @brief 오프라인 셰이더 쿠킹의 일괄 실행입니다. 요청(`ShaderCookRequestCollector` 가 모은다)을 모두 쿠킹하고 매니페스트를 씁니다.
 * @details 언리얼에서 "어떤 셰이더를 컴파일하는가"를 정하는 것은 머티리얼, 버텍스 팩토리, 렌더러이고,
 *          ShaderCore 는 셰이더 하나를 컴파일할 뿐입니다. 이 저장소도 같은 구조입니다: 셰이더 하나를 쿠킹하는 법과 이름 짓기, 최신
 *          판정(`Shader/Compile/ShaderCooker`)은 메커니즘이고, 파이프라인 XML 과 패스 종류(`RenderPassTypeInfo`)를
 *          읽어 요청을 만드는 것은 렌더러의 지식입니다. 둘을 한 곳에 두면 `Shader/` 가 `Renderer/` 를 include 하게
 *          됩니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Dev/Tools/Cook/IShaderCookProvider.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/System/Config/ConfigFileID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    /**
     * @struct ShaderCookSummary
     * @brief 일괄 쿠킹이 한 일입니다. 실패나 계약 위반이 하나라도 있으면 `App --cook-shaders` 는 실패로 끝납니다.
     * @details 주의: 실패한 셰이더를 최신으로 적으면 다음 쿠킹이 그것을 건너뛰어, 문법 오류가 든 셰이더의 옛 바이너리가
     *          종료 코드 0 으로 배포본에 실립니다. 실패는 세어 돌려주고, 실패한 컴파일은 기록을 남기지 않습니다.
     */
    struct [[nodiscard]] ShaderCookSummary
    {
        uint32   _cookedCount{ 0 };            ///< 새로 쿠킹된 바이너리 수
        uint32   _failedCount{ 0 };            ///< 쿠킹하지 못한 것의 수. 컴파일 실패(기록이 없어 다음 쿠킹이 다시 시도한다), 소스 없는 요청, 쓰지 못한 매니페스트, 지우지 못한 옛 바이너리를 센다
        uint32   _contractViolationCount{ 0 }; ///< 바인딩 계약 위반 수
        uint32   _removedCount{ 0 };           ///< 매니페스트에 없어 지운 옛 바이너리 수
        Duration _compile{};                   ///< 묶음 컴파일(최신 판정 · 전처리 · 컴파일 · 쓰기 · 리플렉션)의 벽시계 시간(계측용)
        Duration _reflect{};                   ///< 리플렉션 · 계약 검사에 쓴 시간. 워커마다 잰 것의 합이라 병렬로 돌면 `_compile` 보다 길 수 있다(계측용)
        Duration _total{};                     ///< 쿠킹 전체의 벽시계 시간. 요청 풀기 · 병렬 구간 · 매니페스트 쓰기를 모두 센다(계측용)
        /** @brief 실패도 위반도 없으면 true 입니다. */
        bool isClean() const { return _failedCount == 0 && _contractViolationCount == 0; }
        /** @brief 쿠킹을 시작하지 못한 요약입니다(실패 하나로 센다 — `App --cook-shaders` 가 실패로 끝난다). */
        static ShaderCookSummary makeFailed()
        {
            ShaderCookSummary summary{};
            summary._failedCount = 1;
            return summary;
        }
    };

    /**
     * @enum ShaderCookSampleAxis
     * @brief 표본이 값마다 적어도 한 번 덮을 요청의 축입니다. 규칙 파일은 이 이름을 적습니다.
     * @details 굽기 경로의 갈래는 소스(include · 도메인 · 머티리얼 그래프 생성물) · 진입점 · 스테이지(그래픽 · 컴퓨트 · 지오메트리 · 테셀레이션) · 퍼뮤테이션 define(변형 키)이 정한다.
     *          바인드리스는 형식(SM6.6 의 DX12 · Vulkan)이 정하므로 축이 아니다. 언리얼 `-ShaderCompileWorker` 테스트가 셰이더 형식 · 퍼뮤테이션 대표만 굽는 것과 같은 자리다.
     */
    ENUM()
    enum class ShaderCookSampleAxis : uint8
    {
        Source,
        EntryPoint,
        Stage,
        PermutationDefine,
    };

    /**
     * @struct ShaderCookSampleRule
     * @brief 셰이더 표본 굽기(`App --cook-shaders -cook-shaders-sample`)의 규칙입니다 — 요청을 순서대로 보며 이 축들 가운데 하나라도 아직 덮지 않은 값을 가진 요청만 굽는다(`ShaderBatchCooker::selectSample`).
     */
    REFLECT()
    struct SW_DEV_TOOLS_API ShaderCookSampleRule
    {
        REFLECT_BODY();

        static constexpr ConfigFileID<ShaderCookSampleRule> kConfigFile{ kDevConfigFile, "_shaderCookSample" };

        PROPERTY( Required )
        vector<ShaderCookSampleAxis> _listCoverAxis;

        /** @brief 축이 하나 이상이고 겹치지 않는지 봅니다(`ConfigSubsystem::readConfig` 가 부른다). */
        void validate( ValidationContext& context ) const;
    };

    /**
     * @struct ShaderBatchCooker
     * @brief 요청 수집과 일괄 쿠킹입니다. `App --cook-shaders` 와 테스트가 부릅니다.
     */
    struct SW_DEV_TOOLS_API ShaderBatchCooker
    {
        /**
         * @brief 요청을 순서대로 보며 @p listAxis 의 어느 축에서든 아직 덮지 않은 값을 가진 요청만 고릅니다(퍼뮤테이션이 없는 요청은 빈 define 하나로 센다). 결정적이다 — 같은 요청 목록이면 같은 표본이다.
         * @details 표본은 모든 소스 · 진입점 · 스테이지 · define 을 한 번씩 컴파일 · 리플렉션 · 계약 검사에 지나게 한다. 전체 굽기는 배포 쿠킹(CookAssets — shipping-check)이 본다.
         */
        [[nodiscard]] static vector<ShaderCookRequest> selectSample( const vector<ShaderCookRequest>& listRequest, const vector<ShaderCookSampleAxis>& listAxis );

        /**
         * @brief 렌더 파이프라인 에셋(pipeline XML)과 엔진 기동 데이터(*.defaultassets.xml)를 바탕으로
         *        게임 런타임에 실제로 필요한 셰이더와 퍼뮤테이션만 @p listTargetFormat 의 바이너리로 한꺼번에 쿠킹합니다.
         * @param cookedDir 쿠킹 출력의 루트(`--cooked-dir`). 바이너리는 `<여기>/<domain>/shaders/bin/<rhi>` 에 쓴다 — 씬 · 프리팹 쿠킹본과 같은 스테이징이고, 팩 쿠커가 거기서 담는다
         * @param contentRoot 콘텐츠 루트 디렉터리(비어 있으면 AssetPaths 기준으로 자동 탐색)
         * @param listTargetFormat 대상 포맷들. 요청은 한 번 모아 모든 포맷이 함께 쓴다(열거가 7 만 8 천 요청에 51 초라 포맷마다 다시 모으면 굽기 시간의 대부분이 된다)
         * @param scope Sample 이면 표본(`selectSample`)만 굽는다. 쿠커는 요청 밖의 바이너리를 지우므로 표본은 빈(없는) 스테이징에만 굽는다 —
         *              채워진 스테이징이면 실패다(쿠킹본을 표본으로 덮지 않는다)
         * @return 쿠킹된 수, 실패 수, 계약 위반 수, 지운 옛 바이너리 수. 요청이 하나도 없어도 실패다
         */
        static ShaderCookSummary cookAllShaders( const AbsolutePath&       cookedDir,
                                                 const AbsolutePath&       contentRoot,
                                                 const vector<RHIBackend>& listTargetFormat,
                                                 ShaderCookScope           scope );
        /**
         * @brief 팩 쿠킹의 셰이더 일입니다. 요청을 한 번 모아 @p targetFormat 으로 굽고(`cookAllShaders`) 판정하며(`validateCookedShaders`), 요청이 만드는 바이너리의 스테이징 기준 id
         *        (`engine/shaders/bin/dx12/<파일>`, `PathUtil::normalizePath`)와 그 원본 · 출처 묶음을 @p outMapBinaryOrigin 에 모읍니다(`PackCookParams::_mapRequestedShaderBinary`).
         * @details 팩이 담을 원본(@p uniqueReachedAsset — `PackCooker::collectReachedAssets`)에 출처가 하나도 닿지 않은 요청은 굽지도 판정하지도 않는다(스테이징에서도 지워진다).
         *          바이너리 표는 그런 요청까지 담는다. 팩 쿠커가 이 표로 "닿은 출처가 요청했는데 팩에서 버리는" 바이너리를 경고로 가르고 닿지 않은 변형을 싣지 않는다.
         *          굽기 · 판정 · 표가 따로 모으면 요청 열거(전체 콘텐츠 51 초)를 세 번 한다.
         * @return 요청을 모으지 못했거나 굽기가 깨끗하지 않거나 판정 문제(@p outListProblem 에 적힌다)가 있으면 false 입니다.
         */
        [[nodiscard]] static bool cookShadersForPack( const AbsolutePath& cookedDir, RHIBackend targetFormat, const unordered_set<string>& uniqueReachedAsset,
                                                      PackShaderBinaryMap& outMapBinaryOrigin, vector<string>& outListProblem );

        /**
         * @brief 개발 실행이 쓰는 셰이더(`ShaderRequestUse::Development`)를 이 플랫폼의 모든 검증 백엔드로 셰이더 DDC 에 굽습니다. 하나라도 지면 오류를 남기고 false 입니다.
         * @details 팩 쿠킹은 배포 형식 하나만 구워 나머지 백엔드는 굽는 곳이 없다. 실행은 캐시 미스를 컴파일하지 않고 엔진 패스가 없으면 멈추므로 시나리오 앞에서 굽는다.
         *          요청마다의 기록에 적는다. 소스마다의 기록은 팩 쿠킹이 통째로 쓰는 것이라 함께 돌 때 덮지 않게 한다.
         */
        [[nodiscard]] static bool bakeDevelopmentShaders();
        /**
         * @brief 개발 굽기가 요청 @p requests 를 백엔드 @p backends 로 컴파일하는 변형을 @p outListDesc 에 모읍니다(`bakeDevelopmentShaders` 가 굽는 목록 그대로).
         * @details 그 백엔드가 PSO 를 만들지 않는 스테이지는 빠진다. 장치 능력으로 define 이 느는 형식(`RHIShaderRequest::applyDeviceDefines`)은 능력이 있는 장치의 변형과 없는 장치의 원래
         *          변형을 함께 든다. 실행은 캐시 미스를 컴파일하지 않으므로, 런타임이 청할 수 있는 변형이 여기서 빠지면 그 장치에서 패스가 서지 않는다.
         */
        static void collectBakeVariants( const vector<ShaderCookRequest>& listRequest, const vector<RHIBackend>& listBackend, vector<ShaderCompileDesc>& outListDesc );

        /** @brief 요청 @p listRequest 가 쿠킹하는 도메인(`engine` · `game`)을 처음 나온 순서로 모읍니다. `shaders` 폴더 칸이 없는 요청은 쿠킹도 실패하므로 여기서는 건너뜁니다. */
        static void collectCookedDomains( const vector<ShaderCookRequest>& listRequest, vector<string>& outListDomain );
        /**
         * @brief 이 콘텐츠 트리의 요청이 굽는 도메인마다 쿠킹 스테이징(@p cookedDir)의 @p listTargetFormat 바이너리가 소스와 맞는지 판정해 문제를 @p outListProblem 에 적습니다.
         * @details 굽는 것(`collectAllRequests`)과 판정하는 것이 같은 목록을 본다 — 설정의 도메인을 따로 훑으면 굽지 않는 폴더(에디터가 실행 때 컴파일하는 `editor/shaders`)를 "쿠킹되지 않음" 으로 잡는다.
         *          요청은 한 번 모아 모든 포맷이 함께 쓴다(`cookAllShaders` 와 같은 까닭). 팩의 판정은 닿은 요청만 보는 `cookShadersForPack` 이 한다.
         */
        static void validateCookedShaders( const AbsolutePath& cookedDir, const vector<RHIBackend>& listTargetFormat, vector<string>& outListProblem );
        /**
         * @brief 쿠커가 컴파일할 것(요청 · 엔진 define · include 루트 · 형식마다의 명령줄 인자 · Tint 인자)을 JSON 으로 @p planFile 에 씁니다. 컴파일하지 않습니다. 못 쓰면 false 입니다.
         * @details 엔진을 짓지 않은 워크트리가 셰이더를 쿠커와 같은 인자로 dxc · fxc 실행 파일에 넣어 보는 도구(`py -3 -m Scripts shader-syntax-check`)가 읽는다. 값을 도구가 다시 적으면
         *          표가 바뀔 때 둘이 갈린다(엔진 텍스처 칸 · 정책 define 을 손으로 맞춘 임시 스크립트가 그랬다). 언리얼 `ShaderCompileWorker` 의 작업 파일과 같은 자리다.
         */
        [[nodiscard]] static bool writeCompilePlan( const AbsolutePath& planFile );

        /**
         * @brief 요청 목록을 모두 쿠킹하고, 리플렉션 매니페스트를 쓰고, 매니페스트에 없는 옛 바이너리를 지웁니다(`cookAllShaders` 의 본체).
         * @param cookedDir 쿠킹 출력의 루트(`cookAllShaders` 와 같다). 비면 실패다
         * @details 요청의 셰이더 경로는 에셋 경로다 — 소스 · include 는 컴파일러와 같은 해석기(`ShaderSourceResolver`, 엔진 `AssetPaths`)로 푼다.
         *          소스가 없거나 `shaders` 폴더 밖인 요청도 실패로 셉니다. 조용히 건너뛰면 요청이 어긋난 채 종료 코드 0 으로 끝난다.
         *          요청이 만들지 않는 바이너리는 지웁니다 — 요청 규칙이 바뀌면(퍼뮤테이션 해시 · 셰이더 삭제) 옛 파일이 매니페스트 밖에 남아 `--verify-shaders` 를 지게 한다.
         *          요청 × 포맷의 컴파일 · 리플렉션은 엔진의 병렬 for(`EngineThreadAccess::parallelFor`)로 나눠 돌린다. 산출물(바이너리 · 매니페스트)은 직렬로 돌 때와 바이트 단위로 같다 —
         *          작업마다 자기 결과 칸에만 쓰고, 매니페스트 합치기 · 카운터 합산 · 실패 소스 기록 · 매니페스트 쓰기는 요청 순서대로 직렬로 한다.
         *          같은 바이너리 파일을 만드는 요청이 여럿이면 그 요청들은 한 작업 사슬로 순서대로 돈다(두 스레드가 같은 파일을 쓰지 않는다).
         *          엔진 서비스가 묶이지 않았거나 워커가 없으면 이 스레드가 요청 순서대로 모두 돈다.
         */
        static ShaderCookSummary cookRequests( const AbsolutePath&              cookedDir,
                                               const vector<ShaderCookRequest>& listRequest,
                                               const vector<RHIBackend>&        listTargetFormat );
    };
} // namespace sw
