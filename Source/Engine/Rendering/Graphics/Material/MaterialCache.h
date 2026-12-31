/**
 * @file MaterialCache.h
 * @brief 경로를 키로 Material 소유권을 관리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialChangeLog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHIDevice;
    enum class MaterialQualityLevel : uint8;

    /**
     * @struct MaterialPSOWarmEntry
     * @brief 고정한 머티리얼 하나의 PSO 를 미리 만들 값입니다(셰이더 경로 · define · 해시 · 투명 여부). 게임 스레드가 머티리얼에서 읽어 만든다.
     * @details 렌더 스레드(`FramePSOManager::warmPinnedMaterialPSOs`)는 Material 을 보지 않는다 — 정의 캐시는 게임 스레드가 고치는 값이라 렌더 스레드가 읽으면 경합이다.
     */
    struct MaterialPSOWarmEntry
    {
        string              _shaderPath;
        vector<string>      _listDefine;
        uint64              _shaderPathHash{ 0 };   ///< `Material::getShaderPathHash`
        uint64              _permutationHash{ 0 };  ///< `Material::getPermutationHash`(define · 렌더 칸 해시)
        RenderStateOverride _renderStateOverride{}; ///< `Material::getRenderStateOverride`
        BlendMode           _blendMode{ BlendMode::Opaque };
        bool                _bBaseVariant{ false }; ///< 기본 변형(`Material::computeBaseShaderDefines`)이다 — 미리 만들기가 급한 줄에 넣어 다른 변형보다 먼저 만든다(그동안 대신 그린다)
    };

    /**
     * @class MaterialCache
     * @brief 리소스 상대 경로를 키로 Material 인스턴스를 소유합니다. Scene 은 포인터만 빌립니다.
     * @note 디바이스 수명은 이 캐시의 일이 아닙니다. `Material` 이 멤버 `RHIRenderResourceListener` 로 통보를 받아서 디바이스가 죽고
     *       서는 것을 스스로 통보받습니다. 여기에 일괄 해제나 일괄 재생성 함수를 다시 만들지 마십시오.
     *
     * @note `TextureCache` 와 구조가 같고, 다른 점 둘은 의도한 것입니다. 둘 다 경로를 키로 참조를
     *       세고, 0 이 된 올라온 항목은 `collectUnused` 가 유예 프레임 뒤에 지웁니다. 갈라지는 지점을 여기 적어 둡니다. 적어 두지 않으면 다음 사람이 "한쪽만
     *       고쳐졌나" 로 읽고 맞춰 버립니다.
     *       1. 소유가 `shared_ptr` 입니다. 렌더 패킷이 소유를 빌려 갑니다(`Material.h` 머리 주석).
     *          그래서 캐시가 지워도 GPU 자원은 마지막 `shared_ptr` 이 놓일 때 해제됩니다.
     *          `TextureCache` 는 `unique_ptr` 이라 지우는 자리에서 해제합니다.
     *       2. `acquire` 는 파일을 읽지 않아 늘 성공합니다. `TextureCache` 는 읽기에 성공한 뒤에 셉니다.
     *       게임 스레드 API(`acquire` · `reload`)는 디바이스를 받지 않는다 — 리로드는 엔진이 붙인 디바이스(`linkDevice`)를 쓰고, 백엔드를 바꾸면
     *       `SceneRHISubsystem` 이 떼고 다시 붙인다(언리얼 `UMaterial` 게임 스레드 API 에 RHI 인자가 없다). 초기화는 `initializePending` 한 길이다.
     */
    class SW_API MaterialCache final : public AssetCacheBase
    {
    private:
        struct Impl;

    public:
        /** @brief 머티리얼을 빌리면서 캐시가 할 일입니다(`acquire`). */
        ENUM()
        enum class AcquireMode : uint8
        {
            EntryOnly,  ///< 항목만 만든다. 초기화하면 파일 내용으로 덮이므로 편집 중인 내용을 넣는 미리보기가 쓴다
            Initialize, ///< 초기화 줄에 넣는다(`initializePending`). 없는 파일은 초기화가 실패로 알리고 그려지지 않는다
            Draw,       ///< 파일이 없으면 오류를 남기고 빠진 머티리얼 체커를 대신 빌린다. 초기화 줄에 넣는다. 컴포넌트 · 배치가 쓴다
        };

        /**
         * @class Handle
         * @brief 머티리얼 하나를 빌린 값입니다(`acquire`). 캐시의 참조는 이 값만 세고, 사라질 때 · 다른 값을 옮겨 받을 때 반납합니다.
         * @details 옮겨 받으면 새 값을 쥔 뒤에 옛 값을 반납한다. 머티리얼 포인터를 쥔 것(배치 · 인스턴스)은 이 값보다 먼저 놓는다.
         *          캐시가 먼저 사라졌으면 반납할 곳이 없어 비우기만 한다(`TextureHandle` 과 같다).
         */
        class SW_API Handle
        {
        public:
            Handle() = default;
            /** @brief `MaterialCache::acquire` 가 이미 센 참조를 넘겨받습니다(`Impl` 이 비공개라 캐시만 만든다). */
            Handle( Material& material, const shared_ptr<Impl>& impl, string key );

            /** @brief 빌린 머티리얼입니다(없으면 nullptr 이고 씬 기본 머티리얼로 그린다). */
            Material* get() const { return _material.get(); }
            /** @brief 반납하고 비웁니다. */
            void reset() { _material.reset(); }

        private:
            /** @brief 참조 하나를 캐시에 반납하는 해제자입니다. 머티리얼 객체는 캐시가 소유하므로 지우지 않는다. */
            struct SW_API Release
            {
                weak_ptr<Impl> _impl{};
                string         _key{};

                void operator()( const Material* pMaterial ) const;
            };

        private:
            unique_ptr<Material, Release> _material{};
        };

        /** @brief 캐시 진입점(얻기 · 올리기 · 다시 읽기)이 거는 할당 태그입니다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::Material;
        /** @brief 레지스트리의 종류 이름입니다. `AssetManager::getAssetCache<T>()` 가 이것으로 찾습니다. 종류 정의(`Material::kAssetType`)의 이름 하나를 읽는다. */
        static constexpr const utf8* kAssetTypeName = Material::kAssetType.getNameText();
        /** @brief 한 프레임에 올리는 머티리얼 수의 상한입니다(`initializePending`). 텍스처 요청과 바이트 맞추기가 게임 스레드의 일이라 작게 둔다. */
        static constexpr uint32 kMaxInitsPerFrame = 4;
        /** @brief 빈 캐시로 만듭니다. */
        MaterialCache();
        /** @brief 캐시를 해제합니다. */
        ~MaterialCache() override;

        /** @brief 복사를 금지합니다. */
        MaterialCache( const MaterialCache& ) = delete;
        /** @brief 대입을 금지합니다. */
        MaterialCache& operator=( const MaterialCache& ) = delete;
        /** @brief 이 캐시가 다루는 에셋 종류의 이름입니다. */
        const utf8* getAssetTypeName() const override { return kAssetTypeName; }
        /**
         * @brief 경로의 머티리얼을 빌립니다(없으면 빈 머티리얼 항목을 만든다). 캐시에서 머티리얼을 빌리는 길은 이것 하나다. 빈 경로면 빈 값(씬 기본 머티리얼)입니다.
         * @details 여기서 파일을 읽지 않는다. @p mode 가 초기화 줄에 넣으라고 하면 게임 스레드의 `initializePending` 이 디바이스로 초기화한다 — 컴포넌트는 디바이스를 모른다
         *          (언리얼의 `BeginInitResource` 자리). 이미 초기화했거나 실패한 머티리얼은 줄에 다시 넣지 않는다.
         *          `Draw` 가 없는 파일을 체커로 바꾸는 것은 씬 기본(흰색)으로 그리면 화면에서 빠진 것을 알 수 없어서다(유니티의 마젠타 오류 셰이더 자리).
         *          이미 올라온(`Ready`) 머티리얼은 파일을 다시 확인하지 않는다 — 실행 중에 지운 파일은 올라온 판으로 계속 그린다.
         *          파일은 있는데 내용이 틀린 머티리얼은 초기화(`Material::finishLoad`)가 실패해 그려지지 않고 오류가 남는다.
         */
        [[nodiscard]] Handle acquire( string_view relativePath, AcquireMode mode );
        /**
         * @brief 경로의 Material 을 다시 로드합니다(붙은 디바이스가 없으면 올리지 않는다 — NotTracked).
         * @details 이 스레드가 파일을 읽어 끝낸다(핫 리로드). 읽지 못하면 쥔 머티리얼을 건드리지 않고 Failed 다(이전 판으로 계속 그린다). 언리얼 리임포트도 실패하면 옛 에셋을 둔다.
         */
        [[nodiscard]] ReloadResult reload( const AssetID& assetID );
        /**
         * @brief 다시 로드를 요청합니다. 새 파일과 그 셰이더를 워커가 구한 뒤 `initializePending` 이 입히고, 그때까지 이전 판을 그립니다. 게임 스레드가 부릅니다.
         * @details 고치는 중에 되풀이해 다시 읽는 화면(그래프 창의 미리보기)이 쓴다 — `reload` 는 새 셰이더의 컴파일을 그 자리에서 기다려 고칠 때마다 프레임이 멈춘다.
         *          같은 경로의 앞 요청은 새 요청이 대신한다. 쥔 쪽이 없거나 붙은 디바이스가 없으면 하지 않고, 읽지 못한 파일은 오류를 남긴다.
         */
        void requestReload( const AssetID& assetID );
        /** @brief 다시 로드에 쓸 디바이스를 붙이거나(엔진이 RHI 를 세울 때) 뗍니다(nullptr, 내릴 때). */
        void linkDevice( IRHIDevice* pDevice );
        /**
         * @brief 쥔 머티리얼과 앞으로 만들 머티리얼의 품질 상한 @p level · 셰이더 LOD 상한 @p maxShaderLOD(`Material::setQualityCap`)를 정합니다. 게임 스레드가 부른다.
         * @details 렌더러 서브시스템이 기동 때와 품질 단계를 바꿀 때 엔진 설정의 `RenderSettings::_materialQualityLevel` · `_maxShaderLOD` 를 넣는다. 언리얼이 `r.MaterialQualityLevel` 을
         *          바꾸면 모든 머티리얼을 다시 캐시하는 것(`FMaterialUpdateContext`)과 같은 자리다. 바뀐 머티리얼은 퍼뮤테이션 변경으로 적혀 장면 빌더가 다시 모은다.
         */
        void setQualityCap( MaterialQualityLevel level, uint32 maxShaderLOD );
        /**
         * @brief 초기화 줄(`AcquireMode::Initialize` · `Draw`)의 머티리얼을 읽으라고 요청하고, 읽기를 마친 것을 @p pDevice 에 최대 @p limit 개 올립니다(텍스처 요청 · 레이아웃). 디바이스가 없으면 줄을 그대로 둡니다.
         * @details 게임 스레드가 부른다(`EngineRenderer::submitFrame`. 머티리얼은 게임 스레드 객체다). GPU 자원은 만들지 않으므로 렌더 스레드를 기다리지 않는다 — 상수 버퍼는
         *          렌더 스레드의 프록시가 첫 프레임에 만든다(`MaterialRenderProxy`). 초기화를 마친 고정 머티리얼은 PSO 미리 만들기 값(`MaterialPSOWarmEntry`)으로 옮긴다.
         *          파일 · 부모 · 파라미터 묶음 · 셰이더 레이아웃은 워커가 읽는다(`Material::requestLoad`). 상한이 있으면 기다리지 않고, 읽는 중이거나 상한(`kMaxInitsPerFrame`)을 넘은 것은
         *          다음 호출이 올린다. 그동안 장면 빌더는 씬 기본 머티리얼로 그린다(`GPUSceneBuilder`).
         *          스튜디오 · 베이커처럼 프레임 없이 한 번에 올리는 호출처는 기본값(무제한)을 씁니다. 돌아올 때 줄의 머티리얼이 모두 `Ready` 나 `Failed` 다.
         */
        void initializePending( IRHIDevice* pDevice, FrameCountLimit limit = {} );
        /** @brief 초기화 줄에 들거나 읽는 중인 머티리얼이 있으면 true 입니다(`initializePending` 을 더 불러야 한다). 게임 스레드가 부릅니다. */
        bool hasPendingInitialize() const;
        /** @brief 놓인 지 오래된(`AssetCacheBase::collectUnused`) 머티리얼을 지웁니다. 게임 스레드가 부릅니다. */
        size_t collectUnused( uint32 graceFrames ) override;
        void   dropRetention() override;
        /** @brief 쥔 머티리얼마다 런타임에 바꾼 스위치를 파일 상태로 되돌립니다(`Material::restoreFileValues`). 게임 스레드가 부릅니다. */
        size_t resetGameInstanceValues() override;
        /** @brief 지금 보관 중인 항목 수입니다(놓인 채 유예 중인 것 포함). */
        size_t getCachedCount() const override;
        /** @brief 쥔 에셋마다 한 줄입니다(`AssetCacheBase::collectMemoryEntries`). */
        void collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const override;
        /**
         * @brief 그 경로를 지금 캐시가 보관하고 있는지 반환합니다.
         * @details 놓인 채 유예 중인 항목도 참입니다(핫 리로드가 제자리에서 다시 읽는다). 참조 계수 규율을 밖에서 확인하는 테스트는 `collectUnused( 0 )` 뒤에 본다.
         */
        bool isCached( string_view relativePath ) const override;
        /** @brief 캐시를 비웁니다. GPU 자원은 돌려주지 않습니다(디바이스가 죽은 뒤에만 부릅니다). */
        void clear() override;
        /**
         * @brief 머티리얼 경로(`Material::kAssetType`)면 빌려서(`AcquireMode::Initialize`) 그 `Handle` 을 쥔 토큰을 돌려줍니다(로드는 없다 — 읽기는 초기화가 한다). 아니면 빈 토큰입니다.
         * @details 초기화가 머티리얼의 텍스처를 확보하므로(비동기 로드) 머티리얼 고정이 그 텍스처도 붙든다.
         */
        AssetPin pinAsset( string_view relativePath ) override;
        /**
         * @brief 고정한 머티리얼 가운데 초기화를 마친 것의 PSO 미리 만들기 값을 꺼냅니다(렌더 스레드, 기록 전 — `FramePSOManager::warmPinnedMaterialPSOs`).
         * @details 고정(`pinAsset`)이 줄에 넣고, 게임 스레드의 `initializePending` 이 초기화를 마친 것을 값으로 옮긴다(초기화 전이면 셰이더 경로 · define 을 모른다).
         *          씬에 이미 든 머티리얼은 렌더러가 배치마다 PSO 를 만들므로, 이 줄은 아직 씬에 없는(다음 레벨 · 컷에 나올) 머티리얼의 PSO 생성 히치를 미리 치른다.
         */
        void takePSOWarmEntries( vector<MaterialPSOWarmEntry>& outListEntry );

        /**
         * @brief 렌더 값 변경 기록입니다(`MaterialRenderVersion::bump` 가 바꾼 머티리얼 · 인스턴스를 적는다). 세대가 같으면 어느 머티리얼 · 인스턴스 · 묶음의 렌더 값도 바뀌지 않았다.
         * @details 머티리얼 틱(물 · 식생)이 워커에서 값을 넣을 수 있어 잠금 고리다. 세대는 1 부터라 0 은 "모름" 이다. 프로세스 정적 칸이 아니라 이 캐시(엔진 범위)의 칸이다 —
         *          엔진을 다시 세우면 새로 시작한다. 장면 빌더는 바뀐 주인의 원소만 다시 맞춘다(`GPUMaterialRegistry::refreshMaterialBindings` — 유니티 SRP Batcher 의 바뀐 CBUFFER 만 올리기).
         */
        MaterialChangeLog&       getRenderValueLog() { return _renderValueLog; }
        const MaterialChangeLog& getRenderValueLog() const { return _renderValueLog; }
        /** @brief 퍼뮤테이션 변경 기록입니다(`MaterialPermutation::recordPermutationChange` 가 적는다). 장면 빌더는 바뀐 주인을 쓰는 프리미티브만 다시 모은다. */
        MaterialChangeLog&       getPermutationLog() { return _permutationLog; }
        const MaterialChangeLog& getPermutationLog() const { return _permutationLog; }
        /** @brief 늦게 끝나는 일(덮어쓴 텍스처 로드)을 기다리는 주인입니다. 끝나면 렌더 값 변경 기록에 적힌다 — `initializePending` 이 프레임마다 묻는다. */
        MaterialPendingLoadTracker& getCompletionWatch() { return _completionWatch; }

    private:
        shared_ptr<Impl>           _impl;            ///< `Handle` 이 약한 참조로 지켜본다. 소유는 캐시 하나다
        MaterialChangeLog          _renderValueLog;  ///< `getRenderValueLog`
        MaterialChangeLog          _permutationLog;  ///< `getPermutationLog`
        MaterialPendingLoadTracker _completionWatch; ///< `getCompletionWatch`
    };

    /** @brief `AssetRef<Material>` 은 머티리얼 캐시로 간다. 항목만 빌린다(`AcquireMode::EntryOnly`). 비동기 요청은 없다(GPU 초기화를 게임 스레드가 한다 — `MaterialCache`). */
    template <>
    struct SW_API AssetRefCache<Material>
    {
        static MaterialCache::Handle load( string_view path );
    };
} // namespace sw
