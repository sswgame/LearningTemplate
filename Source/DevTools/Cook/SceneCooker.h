/**
 * @file SceneCooker.h
 * @brief 씬 XML 을 런타임이 바로 읽는 SCN1 바이너리로 쿠킹합니다(엔티티 상태까지 바이너리로).
 * @details 스트리밍하는 씬(`SceneSettings::_bStreaming`)은 엔티티를 격자로 셀에 나눠 같은 쿠킹본에 싣는다(`SceneCellSplitter` — `SceneDocument::_listStreamingCell`). 자리는 계층 루트의
 *          primary 씬 컴포넌트이고, 늘 올라 있는 오브젝트(`GameObject::isAlwaysLoaded`)와 자리가 없는 오브젝트는 기본 목록에 남는다. 셀을 넘는 참조는 쿠킹 실패다.
 *          셀마다 파일을 따로 두지 않는 이유: 쿠킹 기록 · DDC(`CookStore`)는 작업 하나에 출력 하나이고, 기본 파일과 셀 파일이 따로 굽히면 서로 다른
 *          쿠킹의 것이 섞여 실린다.
 */
#pragma once
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    struct CookJobDesc;
    struct SceneDocument;
    struct SceneEngineSubsystems;
    struct ShippedRenderLayer;

    class CookStore;
    class GameObjectManager;
    class TypeRegistry;

    enum class RenderPipelineFeature : uint8;
} // namespace sw

namespace sw
{
    /** @brief 씬 컴포넌트 기능 하나를 배포 계열 파이프라인 하나가 그리지 못하는 자리입니다(`SceneCooker::findMissingRenderFeatures`). */
    struct SceneRenderFeatureGap
    {
        RenderPipelineFeature _feature{};
        string                _layerName{};    ///< 그 파이프라인을 계열에 둔 설정 층(`ShippedRenderLayer::_sourceName`)
        string                _pipelinePath{}; ///< 패스가 없는 파이프라인 파일
    };

    /**
     * @class ShippedRenderFeatureCheck
     * @brief 렌더 기능 대조의 자리(배포 계열이 그리지 못하는 기능)와 대상 범위(팩이 담는 원본)를 한 번 정해 씬 · 프리팹 · 데이터 파일(`RenderFeatureSource`) 쿠킹이 같이 씁니다.
     * @details 기능 출처는 `SceneCooker::collectRenderFeatures`(컴포넌트)와 `RenderFeatureSource`(데이터 파일)이고, 범위 밖 원본(팩이 담지 않는 엔진 · 다른 도메인의 것)은 대조하지 않는다.
     *          언리얼 쿠커가 쿠킹 대상(패키지 참조를 따라 닿은 것)만 플랫폼 검증을 거는 것과 같다.
     */
    class ShippedRenderFeatureCheck
    {
    public:
        ShippedRenderFeatureCheck() = default;
        /** @brief @p listGap 과 범위 @p pReachedAsset(팩이 담을 원본의 에셋 id, nullptr 이면 모든 원본)으로 만듭니다. 집합은 이 값보다 오래 산다. */
        ShippedRenderFeatureCheck( vector<SceneRenderFeatureGap> listGap, const unordered_set<string>* pReachedAsset );

        /** @brief 배포 층과 팩 요구로 자리를 구해(`SceneCooker::findShippedMissingRenderFeatures`) 범위 @p pReachedAsset 와 함께 둡니다. 쿠킹 세션 밖에서 부릅니다. */
        [[nodiscard]] bool collectShipped( const unordered_set<string>* pReachedAsset );

        /** @brief 원본 @p assetID 를 대조해야 하면 true 입니다(자리가 있고 범위 안). */
        bool shouldCheck( string_view assetID ) const;
        /** @brief 쿠킹 작업 키의 설정 해시 @p settingsHash 에 자리와 @p assetID 의 대조 여부를 섞습니다. 설정 파일 · 리치는 작업 입력이 아니라서, 자리가 생기거나 팩이 새로 닿으면 이미 구운 원본도 다시 검사된다. */
        uint64 mixSettingsHash( uint64 settingsHash, string_view assetID ) const;
        /** @brief 원본 @p sourcePath 가 쓰는 기능 @p listFeature 가 자리에 걸리면 자리마다 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validate( string_view sourcePath, const vector<RenderPipelineFeature>& listFeature ) const;
        /** @brief 올라온 데이터 파일 출처(`RenderFeatureSource`)마다 @p contentRoot 의 그 확장자 원본 가운데 범위 안의 것을 읽어 대조합니다. 하나라도 걸리거나 못 읽으면 false 입니다. 쿠킹 세션 밖에서 부릅니다. */
        [[nodiscard]] bool validateDataSources( const AbsolutePath& contentRoot ) const;

    private:
        vector<SceneRenderFeatureGap> _listGap;
        const unordered_set<string>*  _pReachedAsset{ nullptr };
    };

    /**
     * @class SceneCooker
     * @brief 씬 문서의 엔티티 상태를 리플렉션 바이너리로 쿠킹하는 오프라인 단계입니다.
     *
     * @details 왜 C++ 에 있는가. 쿠킹은 모두 엔진 안이다(팩은 `PackCooker`). 특히
     *          엔티티 상태를 바이너리로 만들려면 리플렉션(`TypeInfo` · 프로퍼티 표)이 있어야 하고,
     *          그것은 엔진 안에만 있습니다. 그래서 이 단계만 `App.exe --cook-scenes` 로 넘어옵니다.
     *          셰이더가 `--cook-shaders` 로 넘어오는 것과 같은 이유, 같은 모양입니다.
     *
     *          `.scene.bin` 이 XML 문자열을 담으면 런타임이 엔티티마다 XML 을 다시 파싱합니다. 바이너리 상태는 엔티티당
     *          4254 ns -> 1602 ns 입니다.
     *
     *          엔진 서비스는 부르는 쪽이 묶음(`SceneEngineSubsystems`)으로 넘깁니다 — 쿠킹용 씬도 런타임 씬과 같은 묶음으로 짓고, 전역 표를 다시 찾지 않습니다.
     *          타입 표(`_pTypeRegistry`)가 비어 있으면 쿠킹하지 않고 실패합니다.
     */
    class SceneCooker
    {
    public:
        /**
         * @brief 문서의 각 엔티티 XML 을 바이너리 상태로 쿠킹합니다.
         * @param inoutDoc 대상 문서. 성공한 엔티티는 `_embeddedStateBytes` 가 차고 `_embeddedXML` 이 비워집니다.
         * @param cookedScenePath 쿠킹한 씬 id(`*.scene.bin`)입니다. 쿠킹 변환(`SceneCookTransform`)의 곁 출력 id 가 그 옆이다.
         * @param pOutMissingComponentCount 주면, 모르는 타입으로 지어진 컴포넌트(`MissingComponent`) 수를 받습니다. 하나마다 오류 로그를 남깁니다.
         * @return 바이너리로 바꾼 엔티티 수입니다. 쿠킹 변환이 실패하면 비어 있고 문서는 바뀌지 않습니다.
         *
         * @details 문서를 지은 뒤 쿠킹 변환을 산 오브젝트에 걸고(프리팹 인스턴스 · 중첩 씬 멤버도 같은 길) 그 상태를 굽는다.
         *          왕복으로 검증하고 나서만 바꿉니다. 쿠킹된 바이트를 즉시 되읽어 엔티티 상태 전체가 같은지 본 뒤에 XML 을 버립니다.
         *          모르는 컴포넌트 타입(이 프로세스에 올라오지 않은 모듈의 것 · 이름이 바뀐 타입)은 `MissingComponent` 가 원문을 맡아 왕복을
         *          통과하므로 검증으로는 걸러지지 않습니다 — 그 수를 @p pOutMissingComponentCount 로 받아 쿠킹을 실패시킵니다(`cookAllScenes`).
         */
        [[nodiscard]] static optional<uint32> cookEntityState( const SceneEngineSubsystems& services, SceneDocument& inoutDoc, string_view cookedScenePath,
                                                               uint32* pOutMissingComponentCount = nullptr );

        /**
         * @brief 정적 메시 엔티티를 인스턴스 메시로 묶습니다(언리얼 Packed Level Actor — 레벨 인스턴스를 한 묶음으로 굽는다). 에디터 · 소스 실행은 묶지 않은 원본을 짓는다.
         * @details 묶는 범위: 정적 메시를 묶는 씬(`SceneSettings::usesStaticMeshPacking`)을 넣은 앵커의 직접 멤버(`SceneObjectNode::_instancePacking`)와, 문서 자신이 묶는 씬이면 그 맨 위 엔티티.
         *          묶는 엔티티: 컴포넌트가 메시 컴포넌트 하나(그 형식 그대로)이고 `_bStatic` 이며, 사용자 값이 없고, 부모가 앵커(맨 위면 없음)이고, 아무 엔티티도 가리키지 않는다(부착 · 핸들 — 자식이 있으면 가리킨다).
         *          (주인, 레이어, 메시, 머티리얼, 구간)마다 인스턴스 메시 엔티티 하나로 바꾼다 — 앵커 멤버면 파일 id 는 앵커 범위의 넓은 값, 맨 위면 문서의 가장 큰 id 다음이다.
         *          층: 씬(5)은 메시(6)를 모른다 — 두 형식은 타입 표의 이름과 칸으로 읽고 쓴다. 둘 중 하나라도 표에 없으면 오류다(조용히 묶지 않고 넘어가지 않는다).
         * @return 문서를 지을 수 없거나 형식이 표에 없으면 오류를 남기고 false 이며 문서는 그대로다. 묶을 것이 없으면 true 이고 그대로다.
         */
        [[nodiscard]] static bool packStaticMeshes( const SceneEngineSubsystems& services, SceneDocument& inoutDoc, string_view scenePath );

        /**
         * @brief @p manager 의 컴포넌트가 렌더 파이프라인에 요구하는 기능(볼륨 구름 · 볼륨 안개 · DBuffer 데칼 · 피사계 심도 · 모션 블러 · 빛의 접촉 그림자 · 카메라와 후처리 볼륨의 화면 공간 반사)을 @p outList 에 한 번씩 모읍니다. 컴포넌트 형식 → 기능 표는 이 함수 하나다.
         * @details 적은 값(품질이 바꾸기 전)을 본다. 꺼 둔 오브젝트의 컴포넌트도 센다(실행 중에 켤 수 있다). 실행 중에 세우는 데칼(탄흔 · 피)은 데칼 프리팹 쿠킹이, 실행 중에 렌즈를 쓰는 카메라 프리셋은 데이터 파일 출처(`RenderFeatureSource`)가 본다.
         */
        static void collectRenderFeatures( const GameObjectManager& manager, vector<RenderPipelineFeature>& outList );

        /**
         * @brief 설정 층 @p listLayer 마다 런타임이 고를 파일이 그 층이 끄지 않은(`RenderConfig::isFeatureScaledOff`) 씬 기능을 받는지(`RenderPipelineAsset::supportsFeature`) 보고, 못 받는 자리를 @p outListGap 에 모읍니다.
         * @details 고를 파일은 계열에서 팩 요구 @p listRequired 를 모두 받는 첫 파일이다(`RenderPipelineRequest::choose` 와 같은 규칙). 팩이 `DBufferDecal` 을 요구하지 않으면 프리패스 없는 기본 포워드를 골라
         *          데칼을 그리지 않고, 볼륨 기능은 평범한 하늘 · 안개로 바뀐다. 머티리얼 쪽 `RenderPipelineAsset::findMissingMaterialPass` 와 같은 질의의 씬 판이다.
         *          층이 기능을 끄면(언리얼 장치 프로필의 스케일러빌리티) 패스가 없어도 자리가 아니다. 층에 켜고 끄는 칸이 없는 화면 효과(접촉 그림자 · 화면 공간 반사)는
         *          고른 파일이 뺐다고 적었으면(`RenderPipelineAsset::isDeclaredUnsupported`) 자리가 아니다.
         * @return 계열 파이프라인을 읽지 못했거나 팩 요구를 모두 받는 파일이 계열에 없으면(기동 오류 `FrameRenderer.NoPipelineSupportsFeatures` 와 같은 자리) 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool findMissingRenderFeatures( const vector<ShippedRenderLayer>& listLayer, span<const RenderPipelineFeature> listRequired, vector<SceneRenderFeatureGap>& outListGap );

        /** @brief 배포 설정 층(`ShippedRenderLayer::collect`)과 활성 팩의 요구(`PackEngineSettings::_listRequiredRenderFeature`)로 `findMissingRenderFeatures` 를 구합니다(`ShippedRenderFeatureCheck::collectShipped`). */
        [[nodiscard]] static bool findShippedMissingRenderFeatures( vector<SceneRenderFeatureGap>& outListGap );

        /**
         * @brief @p sourceRoot 아래의 모든 `*.scene.xml` 을 `<cookedDir>/<상대경로>/<이름>.scene.bin` 으로 쿠킹합니다(이름은 `AssetCookPath`).
         * @param sourceRoot 콘텐츠 루트(절대 경로)입니다. 쿠킹본의 상대 경로가 여기서 정해집니다.
         * @param cookedDir 산출물 스테이징 디렉터리(절대 경로). 비어 있으면 아무것도 하지 않고 실패 하나로 셉니다. 모든 타입 공급자가 등록을 끝내기
         *                  전(`TypeRegistry::areAllModuleTypesRegistered` — 기동 단계 `ModuleLoadStage` 전)에 불러도 그렇습니다.
         * @param outFailedCount 읽거나 쓰지 못한 씬 수입니다. 모르는 타입의 컴포넌트가 든 씬도 쓰지 않고 셉니다. 하나라도 있으면 배포본에 그 씬이 없다 —
         *                       쿠킹은 실패다. 다만 활성 게임이 아닌 게임 팩(`game/<다른 게임>/`)의 씬이 등록되지 않은 컴포넌트를 쓰면 세지 않고 건너뜁니다 —
         *                       그 게임 모듈은 이 빌드에 없고, 배포본은 활성 게임의 팩만 엽니다.
         * @return 기록한 씬 파일 수입니다. 씬마다 옆에 프리로드 목록(`<씬>.preload.json`)과 합친 HLOD 메시(`<씬>.hlod.mesh`)도 굽지만 이 수에는 세지 않는다.
         *
         * @param store 기록과 DDC 입니다. 씬마다 작업(`CookJob`) 하나로 베이크하고, 기록이 새것이면 DDC 의 출력을 다시 씁니다(`CookStore::cookFile`).
         * @param reflectionDigest 쿠킹에 한 번 구한 리플렉션 지문(`CookReflectionDigest::compute`)입니다. 다른 쿠커도 같은 값을 받습니다.
         * @param featureCheck 렌더 기능 대조(세션 밖에서 한 번 구한 자리 · 팩 도달 범위)입니다. 프리팹 쿠킹과 같은 값이다.
         * @details 산출물을 소스 옆에 두지 않습니다 — 소스 실행은 쿠킹본을 읽지 않지만(`ContentSource::Source`), 소스 트리에 낡은 `.bin` 을 남기지 않는다.
         *          프리팹은 같은 실행에서 `PrefabCooker::cookAll` 가 쿠킹합니다. 실패를 세지 않으면 배포본(또는 `-cooked-content`)이 그 씬을 열 때에야
         *          "Cooked content requires the cooked scene" 으로 멈춘다.
         *          씬 작업의 입력은 씬이 지어지며 읽은 모든 것(씬, 프리팹, 그 프리팹의 중첩 원본 …)이다. 프리팹 하나를 고치면 그것을 쓰는 씬만 다시 베이크한다.
         */
        static uint32 cookAllScenes( const SceneEngineSubsystems& services, const AbsolutePath& sourceRoot, const AbsolutePath& cookedDir, const CookStore& store,
                                     uint64 reflectionDigest, const ShippedRenderFeatureCheck& featureCheck, uint32& outFailedCount );

        /**
         * @brief 씬 쿠킹 작업의 키 값입니다. 설정 해시는 리플렉션 지문(`CookReflectionDigest`)입니다(쿠킹된 상태의 바이트가 타입 표와 기본값으로 정해진다).
         */
        static CookJobDesc makeCookJobDesc( uint64 reflectionDigest );

        /**
         * @brief 씬 프리로드 목록 쿠킹 작업의 키 값입니다(`ScenePreloadList`). 씬 쿠킹과 따로 도는 작업이라 키가 따로다.
         * @details 설정 해시는 리플렉션 지문이다 — 씬이 지어질 때 읽은 입력(씬 · 프리팹) 말고도 어느 칸이 경로인지와 기본값을 타입 표가 정한다. 형식 버전은 `ScenePreloadList::kVersion`.
         */
        static CookJobDesc makePreloadCookJobDesc( uint64 reflectionDigest );

        /** @brief 씬의 합친 HLOD 메시 쿠킹 작업의 키 값입니다(`SceneHLODMeshCooker`). 씬 쿠킹과 따로 도는 작업이라 키가 따로다. 설정 해시는 리플렉션 지문이다. */
        static CookJobDesc makeHLODMeshCookJobDesc( uint64 reflectionDigest );

        /**
         * @brief @p relativePath(콘텐츠 루트 기준)가 에디터만 여는 씬이면 true 입니다. 에디터 팩(`editor/`)과 에디터 시나리오 픽스처(`…/automation/editor/`)입니다.
         * @details 에디터는 Dev 에만 있고 Dev 런타임은 쿠킹 폴더를 마운트하지 않으므로 쓰일 곳이 없다(언리얼 `DirectoriesToNeverCook`).
         *          에디터 시나리오 픽스처에는 일부러 틀린 씬(`mapcheck_expect_error`)이 있어 지으면 검증 경고가 빌드 로그에 남는다. 씬을 짓는 쿠커(씬 · 내비메시)가 같은 기준으로 거른다.
         */
        static bool isEditorOnlyScene( string_view relativePath );
    };

} // namespace sw
