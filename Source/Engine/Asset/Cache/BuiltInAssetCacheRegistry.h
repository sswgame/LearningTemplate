/**
 * @file BuiltInAssetCacheRegistry.h
 * @brief 엔진 기능 폴더가 자기 에셋 캐시를 `AssetManager` 에 등록하는 창구입니다. 캐시 클래스의 .cpp 에 `SW_BUILT_IN_ASSET_CACHE` 한 줄을 둡니다.
 * @details `Resource` 는 레지스트리만 갖고 기능 캐시(Material · Mesh · Skeleton · Fracture …)의 타입을 모릅니다. 기능 폴더가 정적 초기화에서 이 표에
 *          만드는 함수를 올리고, `AssetManager` 는 생성자에서 표를 훑어 캐시를 만들고 소유합니다 — 의존은 기능 → Resource 한 방향입니다.
 *          언리얼 서브시스템(모듈이 자기 타입을 올리고 엔진이 인스턴스를 만든다) · 고도 `register_types` 의 `add_resource_format_loader` 와 같은 모양입니다.
 *
 *          캐시는 모두 매니저마다 하나씩 만들고 매니저가 지웁니다. 정적 창구(`MeshCache::acquire` 등)는 `engine::getSubsystem<AssetManager>().getAssetCache<T>()` 로
 *          자기 캐시를 찾는다 — 예전의 "공유 캐시"(엔진 수명 범위가 소유한 객체를 빌려 올림)는 없다. 다시 읽을 파일이 없는 캐시(코드로 짓는 값 표)는
 *          `kReloadable` 을 거짓으로 가린다(`AssetCache` 의 `AssetCacheSource::Built`).
 *
 * @note 표는 Engine 이미지 안에서만 채웁니다. 모듈(게임 · 키트)의 캐시는 `AssetManager::registerAssetCache` 로 올리고 내려가기 전에 그 구독을 놓습니다 —
 *       이 표의 항목은 내리지 않으므로, 모듈이 쓰면 언로드 뒤 죽은 함수를 가리킵니다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Asset/Cache/AssetCacheBase.h"

namespace sw
{
    /**
     * @brief 캐시 형식 @p TCache 의 비가상 멤버 `reload( assetID )` 를 부르는 리로드 함수입니다(`getAssetCacheReloadFunction`).
     * @details 멤버가 `ReloadResult` 를 돌려주지 않으면(예전 `void`) 이 `return` 이 컴파일되지 않는다 — 결과를 버리는 캐시를 등록할 수 없다.
     */
    template <typename TCache>
    ReloadResult reloadAssetCache( AssetCacheBase& cache, const AssetID& assetID )
    {
        return static_cast<TCache&>( cache ).reload( assetID );
    }

    /**
     * @brief 캐시 형식 @p TCache 의 리로드 함수입니다. 다시 읽을 파일이 없는 캐시(`TCache::kReloadable` 이 거짓)와 배포 빌드는 `nullptr` 이고 리로드 본문을 참조하지 않는다.
     */
    template <typename TCache>
    constexpr AssetCacheReloadFunction getAssetCacheReloadFunction()
    {
        if constexpr ( build::kShipping == false && TCache::kReloadable )
            return &reloadAssetCache<TCache>;
        else
            return nullptr;
    }

    /** @brief 캐시를 하나 만듭니다. */
    using CreateAssetCacheFunction = unique_ptr<AssetCacheBase> ( * )();

    /** @struct BuiltInAssetCacheRegistration @brief 등록 줄 하나입니다. 등록한 .cpp 의 정적 저장소에 있습니다. */
    struct BuiltInAssetCacheRegistration
    {
        static constexpr const utf8* kEntryKind = "Built-in asset cache";

        const utf8*              _pName;   ///< 등록 식별자(`SW_BUILT_IN_ASSET_CACHE` 의 id — 겹치면 두 자리와 함께 거절한다)
        CreateAssetCacheFunction _pCreate; ///< 만드는 함수
        AssetCacheReloadFunction _pReload; ///< 핫 리로드 함수(배포 · 다시 읽을 파일이 없는 캐시는 nullptr)

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pCreate != nullptr; }
        /** @brief 등록 목록입니다(올린 순서). Engine 이미지의 함수 정적입니다. */
        SW_API static RegistrationList<const BuiltInAssetCacheRegistration>& getEntries();
    };
} // namespace sw

namespace sw
{
    /**
     * @class BuiltInAssetCacheRegistry
     * @brief 엔진 내장 캐시의 등록표입니다. 정적 초기화에서 채우고 `AssetManager` 생성자가 읽습니다.
     * @details 등록 순서는 링크 순서라 정해져 있지 않습니다. 매니저는 만든 뒤 종류 이름 순으로 늘어놓아 비우기 순서를 고정합니다.
     */
    class BuiltInAssetCacheRegistry : public NamedEntryRegistry<BuiltInAssetCacheRegistration>
    {
    public:
        /** @brief 지금까지 올라온 등록 줄입니다(올린 순서). */
        static const vector<const BuiltInAssetCacheRegistration*>& getAll() { return BuiltInAssetCacheRegistration::getEntries().getItems(); }
    };
} // namespace sw

namespace sw
{
    /** @brief `SW_BUILT_IN_ASSET_CACHE` 가 두는 정적 등록자입니다(모듈이 내려가면 뺀다). */
    SW_DEFINE_NAMED_ENTRY_REGISTRAR( BuiltInAssetCacheRegistrar, BuiltInAssetCacheRegistration );

    /** @brief 캐시를 만드는 함수입니다. 캐시 타입이 완전한 자리(그 캐시의 .cpp)에서 실체화합니다. */
    template <typename TCache>
    unique_ptr<AssetCacheBase> createBuiltInAssetCache()
    {
        // 기반 포인터로 지우므로 정렬 할당을 쓰는 타입이면 해제가 어긋난다.
        static_assert( kUsesAlignedAllocation<TCache> == false, "built-in asset cache must not be over-aligned" );
        return make_unique<TCache>();
    }
} // namespace sw

/**
 * @brief 캐시 @p Type 을 내장 캐시로 등록합니다(캐시의 .cpp, 파일 범위, `namespace sw` 안). 매니저마다 하나씩 만듭니다.
 * @param id 정적 이름을 만드는 식별자입니다(템플릿 인스턴스 `SharedAssetCache<Skeleton>` 처럼 형식 이름이 식별자가 아닐 수 있다).
 * @details 리로드 함수는 형식이 정한다(`getAssetCacheReloadFunction`) — 다시 읽을 파일이 없는 캐시(`AssetCacheSource::Built` 정책)는 저절로 없다.
 */
#define SW_BUILT_IN_ASSET_CACHE( id, Type ) \
    SW_STATIC_REGISTRATION( builtInAssetCache, ::sw::BuiltInAssetCacheRegistration, ::sw::BuiltInAssetCacheRegistrar, id, #id, &::sw::createBuiltInAssetCache<Type>, ::sw::getAssetCacheReloadFunction<Type>() )
