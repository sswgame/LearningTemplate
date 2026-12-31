/**
 * @file PrefabCache.h
 * @brief 프리팹 로드 캐시와 스폰입니다 — 로드 작업 · 캐시 · 스폰 · 중첩 스폰 · 펼치기 · 쿠킹.
 * @details 에셋 형식은 `PrefabAsset.h` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/Serialization/PrefabOverrides.h"
#include "Engine/World/Object/Prefab/SpawnLifetime.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Component;
    class ObjectStateBatch;
    struct ObjectSaveParams;
    class PrefabCache;
    template <typename TPolicy>
    class AssetLoadTable;
    struct PrefabLoadPolicy; // 정의는 PrefabCache.cpp(표 `AssetLoadTable` 의 정책 — 강한 참조)

    /**
     * @class PrefabLoadOperation
     * @brief 프리팹 로드 하나의 공유 상태입니다. 로드 단계에서 파일을 읽고 중첩 원본을 확인해 캐시에 넣습니다(완료 단계 없음).
     * @details 로드 작업은 캐시를 원시 포인터로 가리킨다 — 캐시 소멸자가 진행 중인 로드를 모두 기다리므로(`~PrefabCache`) 단계를 실행하는 동안 캐시는 살아 있다.
     */
    class SW_API PrefabLoadOperation final : public AssetLoadOperation
    {
    public:
        using AssetType = const PrefabAsset;

        /** @brief @p path 는 요청한 경로입니다(캐시 키는 표가 정책으로 구한다 — `PrefabCache::makeCacheKey`). */
        PrefabLoadOperation( PrefabCache* pCache, string_view path );

        /** @brief 읽은 프리팹입니다. `Ready` 일 때만 값이 있습니다(`AssetHandle::get` 이 상태를 본다). */
        const shared_ptr<const PrefabAsset>& getAsset() const { return _pAsset; }
        /** @brief 이 프리팹을 스폰할 때 함께 읽힐 에셋입니다(`PrefabAsset::getSpawnAssetPaths`). */
        void collectReferencedAssetPaths( vector<string>& inoutListPath ) const override;

    protected:
        [[nodiscard]] expected<void> runLoad() override;

    private:
        friend class AssetLoadTable<PrefabLoadPolicy>; // 캐시 적중은 읽지 않고 `_pAsset` 을 채워 `Ready` 로 만든다

        PrefabCache*                  _pCache;
        shared_ptr<const PrefabAsset> _pAsset;
    };

    /**
     * @brief 프리팹을 로드하고 스폰하는 캐시입니다.
     * @details 캐시는 프리팹을 `shared_ptr` 로 나눠 준다. 원시 포인터를 내주면 다시 읽기(`reload`)가 항목을 버리는 순간 쥔 쪽이 해제된 메모리를 본다.
     */
    REFLECT( DevReflect )
    class SW_API PrefabCache final : public AssetCacheBase
    {
    public:
        /**
         * @brief 중첩 부품 스폰(`PrefabCache::spawnNestedInstances`)의 결과입니다.
         * @details 건너뛴 노드(원본을 못 읽음 · 상태나 덮어쓴 것을 못 얹음 · 순환 · 부모를 건너뜀)를 센다. 노드마다 경고만 하면 부르는 쪽 · 서버는 부품이 빠진 것을 알 수 없다.
         */
        REFLECT( DevReflect )
        struct [[nodiscard]] NestedSpawnResult
        {
            REFLECT_BODY( DevReflect );
            uint32 _createdCount = 0; ///< 만든 부품 수
            uint32 _skippedCount = 0; ///< 건너뛴 노드 수

            /**
             * @brief 건너뛴 노드가 없으면 true 이고, 있으면 인스턴스 @p instanceName 과 수를 오류로 알리고 false 입니다.
             * @details 프리팹 스폰 · 씬 로드 · 쿠킹이 같은 규칙으로 판정한다. 부품이 빠진 채 성공을 돌려주면 받은 쪽 · 서버가 빠진 것을 알 길이 없다.
             */
            [[nodiscard]] SW_API bool validateComplete( string_view instanceName ) const;

            NestedSpawnResult& operator+=( const NestedSpawnResult& other )
            {
                _createdCount += other._createdCount;
                _skippedCount += other._skippedCount;
                return *this;
            }

        private:
            /** @brief 건너뛴 노드가 없으면 true 입니다. */
            FUNCTION( TestCallable )
            bool isComplete() const { return _skippedCount == 0; }
        };

        REFLECT_BODY( DevReflect );
        /** @brief 캐시 진입점(읽기 · 스폰 · 중첩 인스턴스)이 거는 할당 태그입니다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::Scene;
        /** @brief 레지스트리의 종류 이름입니다(프리팹 종류 정의의 이름). `AssetManager::getAssetCache<T>()` 가 이것으로 찾습니다. */
        static constexpr const utf8* kAssetTypeName = PrefabAsset::kAssetType.getNameText();
        /** @brief 빈 프리팹 캐시로 만듭니다. */
        PrefabCache();
        /** @brief 진행 중인 로드를 기다린 뒤 캐시된 프리팹을 정리합니다(워커의 로드가 사라진 캐시에 쓰지 않게). */
        ~PrefabCache() override;

        /** @brief 복사를 금지합니다. */
        PrefabCache( const PrefabCache& ) = delete;
        /** @brief 대입을 금지합니다. */
        PrefabCache& operator=( const PrefabCache& ) = delete;

        /**
         * @brief 프리팹 로드를 요청합니다. 캐시에 있으면 준비된 핸들, 누가 읽는 중이면 그 로드, 아니면 워커가 읽습니다(엔진 태스크가 없으면 이 자리에서).
         * @details Dev 는 XML 저작본을, Shipping 은 쿠킹된 .prefab.bin 만 읽습니다. 캐시 키는 확장자를 뺀 정규화 경로입니다.
         *          중첩 원본은 그 로드 안에서 같은 스레드가 읽는다 — 다른 스레드의 로드를 기다리지 않으므로 순환한 프리팹 둘을 두 워커가 동시에 읽어도 멈추지 않는다.
         */
        PrefabHandle request( string_view assetRelativePath );
        /** @brief 프리팹을 로드합니다. `request` 와 같은 로드 작업을 기다립니다(새 로드는 이 자리에서 읽는다). 읽지 못하면 nullptr 입니다. */
        shared_ptr<const PrefabAsset> loadPrefab( string_view assetRelativePath );
        /**
         * @brief 프리팹을 스폰합니다. @p lifetime 이 상태인지 모습인지 정하며, 모습이면 중첩 인스턴스까지 계층째 파생으로 표시합니다.
         * @details 컴포넌트 틱 중이면 오브젝트는 바로 반환하고 프리팹 상태는 틱 직후(구조 변경 큐)에 채운다. 그때까지 오브젝트는 비어 있다.
         *          상태를 쓰지 못하거나 중첩 부품을 하나라도 건너뛰면 오류를 알리고 그 오브젝트를 지운다(부품이 빠진 오브젝트를 성공으로 내주지 않는다). 틱 안에서 스폰하고 바로 초기화하려면 `executeOrDeferPostTick` 으로 감싼다.
         *          씬에 놓인 인스턴스는 이 함수를 거치지 않는다. 씬은 프리팹 원형에 덮어쓴 값만 얹어 만든다(`Scene::instantiate`, `PrefabOverrides`).
         */
        GameObject* spawn( GameObjectManager* pGameObjectManager, string_view assetRelativePath, SpawnLifetime lifetime, const utf8* pInstanceName = nullptr );
        /**
         * @brief 씬 @p manager 가 받은 에셋 매니저(`GameObjectManager::getSceneEngineSubsystems` 의 `_pAssetManager`)의 프리팹 캐시로 `spawn` 합니다. 매니저가 없으면(바인딩 전 · 테스트 씬) nullptr 입니다.
         * @details 언리얼 `UWorld::SpawnActor` 자리다. 씬 안 코드가 스폰마다 에셋 매니저 널 검사 + `getAssetCache<PrefabCache>()` 삼항을 다시 쓰지 않는다.
         */
        static GameObject* spawnInScene( GameObjectManager& manager, string_view assetRelativePath, SpawnLifetime lifetime, const utf8* pInstanceName = nullptr );
        /**
         * @brief @p asset 의 중첩 인스턴스를 @p pRoot(그 프리팹의 인스턴스 루트) 아래에 스폰합니다. 원본의 중첩 인스턴스까지 재귀로 스폰합니다.
         * @details `spawn` 과 씬 로드(`Scene::instantiate`)가 루트 상태를 읽은 뒤 부른다. 노드마다 원본 프리팹에 오버라이드를 얹은 상태로 오브젝트를 만들고
         *          부모 오브젝트의 `_attachKey` 컴포넌트(없으면 primary)에 붙이며, 만든 오브젝트를 `PrefabInstanceRegistrySubsystem` 에 부품으로 기록한다.
         *          원본을 읽지 못한 노드와 그 아래 노드는 건너뛰고 경고하며 결과에 센다. 바깥 인스턴스를 남길지는 부르는 쪽이 정한다
         *          (`spawn` 은 실패로 보고, 씬 로드는 유니티 Missing Prefab 처럼 바깥 인스턴스를 남긴다).
         *          스폰이 같은 프리팹을 다시 펼치면(로드 뒤 원본을 고쳐 생긴 순환) 그 노드에서 멈추고 오류를 알린다.
         *          구조 변경이 막힌 틱 안에서는 부르지 않는다(`spawn` 은 틱 뒤로 미룬 자리에서 부른다).
         *          노드 오버라이드 안의 `<Part>` 는 그 노드 아래 부품에, @p listPartOverride 는 @p pRoot 아래 부품에 얹는다 — 바깥 것이 나중에 얹혀 이긴다.
         * @param listPartOverride 인스턴스가 부품에 덮어쓴 것(씬 오브젝트의 `<Part>`, `PrefabOverrides::collectPartOverrides`)입니다. 스폰한 부품에 닿지 않은 항목은 경고합니다.
         * @param pOwnerBatch 부품에 덮어쓴 것이 가리키는 다른 오브젝트를 저장된 id 로 찾을 배치(@p pRoot 를 읽은 씬 로드)입니다. 없으면 바깥 참조가 없는 스폰이다(nullptr).
         * @param savedIDScope 덮어쓴 것의 참조 id 에 XOR 하는 값입니다(`GameObjectNode::_idScope`). @p pOwnerBatch 가 있을 때만 뜻이 있다.
         * @return 만든 부품 수와 건너뛴 노드 수입니다.
         */
        NestedSpawnResult spawnNestedInstances( GameObject* pRoot, const PrefabAsset& asset, const vector<PrefabPartOverride>& listPartOverride, const ObjectStateBatch* pOwnerBatch, uint64 savedIDScope );
        /**
         * @brief @p root(@p asset 의 인스턴스 루트) 아래 부품 가운데 스폰한 그대로가 아닌 것의 덮어쓴 것을 모읍니다(비우고 채웁니다, 경로 순서는 스폰 순서).
         * @details 기준은 같은 프리팹을 씬 밖 임시 매니저에 덮어쓴 것 없이 스폰한 부품이다 — 노드 오버라이드 · 안쪽 `<Part>` 까지 스폰과 같은 식이라
         *          고치지 않은 부품은 적히지 않는다. 씬 저장(인스턴스 씬 오브젝트의 `<Part>`)과 Apply to Prefab(바깥 프리팹 노드의 `<Part>`)이 쓴다.
         *          옮긴 부품(`isAttachedNestedPart` 가 false)과 부품 키가 없는 부품(에디터가 프리팹을 만들며 들인 것)은 적지 않는다.
         *          구조 변경이 막힌 순회(`forEachGameObject`) 안에서는 부르지 않는다 — 임시 매니저에 오브젝트를 만든다.
         * @param pMapSavedID 부품이 가리키는 다른 오브젝트를 이 표의 id 로 적습니다(씬 저장, 부품의 핸들을 씬 오브젝트로 이은 것). 없으면 바깥 참조를 적지 않습니다(프리팹, 바깥이 없다).
         * @param listLoadedPart 이 인스턴스가 읽은 `<Part>` 입니다. 대상 없는 것(사라진 부품 · 부품 안의 사라진 컴포넌트)을 결과 끝에 다시 담는다 —
         *                    같은 경로가 둘이면 차례로 얹히므로 값은 바뀌지 않는다(`PrefabOverrides::appendUnusedEntries`).
         * @return 기준 스폰이나 비교에 실패하면 false 입니다.
         */
        [[nodiscard]] bool collectPartOverrides( const GameObject& root, const PrefabAsset& asset, const unordered_map<uint64, uint64>* pMapSavedID, vector<PrefabPartOverride>& outListPartOverride,
                                                 const vector<PrefabPartOverride>& listLoadedPart = {} );
        /**
         * @brief @p root 아래 부품을 @p baseRoot 아래 같은 경로의 부품과 견주어 덮어쓴 것을 모읍니다(비우고 채웁니다). @p listLoadedPart 의 대상 없는 것도 뒤에 담습니다.
         * @details 기준 @p baseRoot 는 프리팹 인스턴스면 덮어쓴 것 없이 스폰한 것(`collectPartOverrides`), 씬 인스턴스 멤버면 내부 씬이 세운 것이다
         *          (내부 씬이 부품에 덮어쓴 값은 바깥 씬의 차이가 아니다). 각 부품은 @p partParams · @p baseParams 로 저장하고 부모에 붙은 자리는 적지 않는다.
         */
        [[nodiscard]] static bool collectPartDifferences( const GameObject& root, const GameObject& baseRoot, const ObjectSaveParams& partParams, const ObjectSaveParams& baseParams,
                                                          vector<PrefabPartOverride>& outListPartOverride, const vector<PrefabPartOverride>& listLoadedPart );
        /**
         * @brief @p inoutAsset 의 중첩 인스턴스를 쿠킹본 형식으로 펼칩니다 — 노드마다 원본에 오버라이드를 얹은 최종 상태를 싣고, 원본의 중첩 인스턴스를 뒤 노드로 덧붙입니다.
         * @details 쿠킹은 펼친다. 로드 시간 기준이다 — 참조를 남기면 배포본이 스폰할 때마다 원본 프리팹을 하나씩 열고 원형 상태를 만들어 오버라이드를
         *          얹어야 하지만, 펼친 쿠킹본은 파일 하나를 읽고 상태를 그대로 쓴다(언리얼 Packed Level Actor 가 쿡에서 레벨 인스턴스를 굳히는 것과 같다).
         *          원본 수정이 퍼지는 것은 다시 쿠킹할 때다(쿠킹은 늘 저작본 전체를 다시 만든다). 원본을 읽지 못하면(없음 · 순환) false 이고 에셋은 그대로다.
         */
        [[nodiscard]] bool flattenNestedInstances( PrefabAsset& inoutAsset );
        /**
         * @brief 캐시에서 프리팹 하나를 버립니다. 다음 `loadPrefab` 이 디스크를 다시 읽습니다(에디터 핫 리로드).
         * @details 지금 살아 있는 오브젝트는 바뀌지 않는다. 보장하는 것은 "다음에 만드는 인스턴스에 고친 내용이 나온다"이다. 스폰할 때와
         *          씬을 다시 읽을 때가 그렇다. 씬은 프리팹 인스턴스의 덮어쓴 값만 저장하므로(`PrefabOverrides`) 다시 읽은 씬의 인스턴스에는
         *          고친 프리팹의 값이 퍼지고, 인스턴스가 덮어쓴 값은 그대로 남는다. 중첩 인스턴스를 가진 프리팹도 함께 버린다 — 고친 원본이 순환을
         *          만들었는지 다음 로드가 다시 본다(상위 프리팹은 원본을 경로로만 가지므로 버리지 않아도 고친 원본이 퍼진다).
         *          변형도 함께 버린다 — 읽을 때 부모를 합쳐 들고 있으므로 다음 로드가 다시 합쳐야 고친 부모가 퍼진다.
         *          든 원본이 읽히지 않으면(깨진 XML) 아무것도 버리지 않고 Failed 다 — 다음 스폰도 이전 판으로 한다. 들고 있지 않은 경로는 NotTracked 다.
         */
        [[nodiscard]] ReloadResult reload( const AssetID& assetID );
        /** @brief 이 캐시가 다루는 에셋 종류의 이름입니다. */
        const utf8* getAssetTypeName() const override { return kAssetTypeName; }
        /** @brief 그 프리팹을 캐시가 지금 가지고 있으면 true 입니다. */
        bool isCached( string_view assetRelativePath ) const override;
        /** @brief 지금 보관 중인 항목 수입니다. */
        size_t getCachedCount() const override;
        /** @brief 쥔 에셋마다 한 줄입니다(`AssetCacheBase::collectMemoryEntries`). */
        void collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const override;
        /** @brief 캐시를 통째로 비웁니다. 다음 `loadPrefab` 이 디스크를 다시 읽습니다. */
        void clear() override;
        /** @brief 도메인 아래 프리팹과 다른 프리팹을 원본으로 둔 프리팹(변형 · 중첩)을 뗍니다(`reload` 와 같은 범위 — 뗀 원본을 합쳐 든 칸이 남지 않게). */
        size_t evictDomain( string_view domain ) override;
        /** @brief 프리팹 경로(`kAssetType` 의 접미사)면 `request` 의 로드 작업(곧 프리팹)을 토큰 겸 로드로 내줍니다. 아니면 빈 토큰입니다. */
        AssetPin pinAsset( string_view relativePath ) override;

        /**
         * @brief 경로의 캐시 키입니다 — 정규화하고 확장자(`.bin` · `.xml` · `.json`)를 뗀 경로입니다.
         * @details 캐시 · 핫 리로드 · 순환 검사 스택(`PrefabPathStack::makeKey`) · 에셋의 참조 수집과 변형 읽기가 같은 키를 쓴다.
         */
        static string makeCacheKey( string_view assetRelativePath );

    private:
        friend class PrefabLoadOperation;
        friend class PrefabAsset; // 변형의 부모를 읽는다(`loadVariantBase`)

        /**
         * @brief 변형의 부모를 읽습니다 — @p pCache 가 있으면 그 캐시로(변형 여럿이 부모 하나를 함께 씁니다), 없으면 디스크에서 바로. 순환 · 깊이 초과 · 없는 부모는 오류를 남기고 nullptr 입니다.
         */
        [[nodiscard]] static shared_ptr<const PrefabAsset> loadVariantBase( PrefabCache* pCache, const string& basePath, string_view sourceName );

        /** @brief `request` 와 `loadPrefab` 의 본문입니다. 새 로드를 @p placement 에서 시작합니다(동기 API 는 이 자리에서 읽는다 — `TaskExecutionThread`). */
        PrefabHandle requestWith( string_view assetRelativePath, TaskExecutionThread placement );

        /**
         * @brief 캐시를 보고 없으면 이 스레드에서 읽어 넣습니다(로드 단계 본문 · 중첩 원본). 읽지 못하면 nullptr 입니다.
         * @details 읽는 사이 캐시를 버렸으면(`reload` · `clear` — 세대가 바뀜) 결과를 캐시에 넣지 않고 요청한 쪽에만 준다(옛 파일 내용이 다시 살아나지 않게).
         */
        shared_ptr<const PrefabAsset> loadOnCallingThread( string_view assetRelativePath );
        /**
         * @brief 스폰한 오브젝트에 프리팹 상태와 이름을 쓰고 중첩 인스턴스를 스폰합니다. 바로 하는 스폰과 틱 뒤로 미룬 스폰, 부품 기준 스폰이 같이 씁니다.
         * @return 루트 상태를 쓰지 못하면 nullopt, 아니면 중첩 부품 스폰 결과입니다(건너뛴 노드를 실패로 볼지는 부르는 쪽이 정한다).
         */
        [[nodiscard]] optional<NestedSpawnResult> applySpawnState( GameObject& gameObject, const PrefabAsset& asset, string_view instanceName );
        /**
         * @brief 막 읽은 @p asset 의 중첩 인스턴스가 순환하지 않는지 봅니다(원본을 재귀로 로드한다). 이 프리팹이 순환에 들면 오류를 알리고 false 입니다.
         * @details 순환은 로드 오류다 — 순환에 든 프리팹은 캐시에 들지 않고 `loadPrefab` 이 nullptr 를 돌려준다. 순환 밖에서 그 프리팹을 놓은 프리팹은 로드되고
         *          그 노드만 스폰할 때 건너뛴다. 원본이 없는 노드는 경고만 한다.
         */
        [[nodiscard]] bool validateNestedInstances( const PrefabAsset& asset, const string& cacheKey );
        /** @brief 노드 하나의 오브젝트 상태(원본 + 오버라이드, 또는 펼친 상태)를 만듭니다. 원본 노드면 @p outSource 에 원본 프리팹을 줍니다. 실패하면 false 입니다. */
        [[nodiscard]] bool tryMakeNestedInstanceState( const PrefabInstanceNode& node, string& outStateXML, shared_ptr<const PrefabAsset>& outSource );
        /**
         * @brief `flattenNestedInstances` 의 재귀 단계입니다 — @p asset 의 노드를 펼쳐 @p inoutListNode 끝에 더합니다. 루트 노드의 부모는 @p parentIndex 입니다.
         * @param parentPath 부모 노드의 부품 경로입니다(맨 바깥은 빈 글). 펼친 노드의 `_partPath` 가 이 아래에 붙습니다.
         * @param listPartOverride 바깥 노드들의 `<Part>` 입니다(바깥 프리팹 루트에서의 경로). 펼친 상태에 베이크해 넣습니다.
         */
        [[nodiscard]] bool appendFlattenedNodes( const PrefabAsset& asset, int32 parentIndex, string_view parentPath, const vector<PrefabPartOverride>& listPartOverride,
                                                 vector<PrefabInstanceNode>& inoutListNode );
        /**
         * @brief `spawnNestedInstances` 의 재귀 단계입니다. @p listPartOverride 의 경로는 맨 바깥 인스턴스 루트에서 측정한 것이고, @p pRoot 는 그 경로 @p rootPath 의 부품입니다.
         * @param inoutListSpawnedPath 스폰한 부품 가운데 @p listPartOverride 가 덮어쓴 것의 경로를 끝에 더합니다(닿지 않은 `<Part>` 를 알리는 데 씁니다).
         */
        NestedSpawnResult spawnNestedInstancesUnder( GameObject* pRoot, const PrefabAsset& asset, string_view rootPath, const vector<PrefabPartOverride>& listPartOverride,
                                                     const ObjectStateBatch* pOwnerBatch, uint64 savedIDScope, vector<string>& inoutListSpawnedPath );

        /**
         * @brief 프리팹 @p assetRelativePath 의 칸이 어디서 왔는지 변형 사슬을 따라 찾습니다. "이 칸이 어디서 왔나" 의 답이고 인스펙터 같은 도구가 묻습니다.
         * @param componentKey 컴포넌트 지역 id 키(`#<16진>`)입니다. 비면 오브젝트 자기 칸입니다.
         * @return 그 칸을 마지막으로 적은 프리팹 경로입니다(변형이 아니거나 어느 변형도 적지 않았으면 사슬 맨 위 프리팹). 읽지 못하면 빈 글입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        string loadFieldOrigin( string_view assetRelativePath, string_view componentKey, string_view fieldName );

    private:
        /// @brief 경로 → 프리팹(강한 참조) · 진행 중 로드 · 읽으며 남긴 바이트 · 세대입니다(공유 에셋 · 메시와 같은 표, 정의는 .cpp 의 정책이라 포인터로 든다).
        unique_ptr<AssetLoadTable<PrefabLoadPolicy>> _pTable;
    };
} // namespace sw
