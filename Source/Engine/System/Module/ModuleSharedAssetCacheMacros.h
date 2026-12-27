/**
 * @file ModuleSharedAssetCacheMacros.h
 * @brief 모듈 종류의 공유 캐시를 모듈 서브시스템으로 올리는 매크로입니다. 모듈 서브시스템 등록자(맨 위 층)를 쓰므로 낮은 층이 보는 `SharedAssetCacheSubsystem.h` 와 나눈다.
 */
#pragma once
#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"

/**
 * @brief 모듈(GameFramework · 키트 · 게임)의 종류 @p AssetType 의 정의를 적고(@p ... 는 `AssetTypeDesc` 값), 그 모듈에서 인스턴스화해(@p ExportMacro 로 내보낸다 — 게임처럼 내보내지 않으면 빈 칸)
 *        모듈 서브시스템으로 등록하며, 같은 정의로 종류를 등록합니다(`SW_ASSET_TYPE`). 인스턴스화하는 .cpp, `namespace sw` 안에 둔다.
 * @details 서브시스템 형식은 익명 네임스페이스에 둔다 — 등록부가 이름(`SW_SUBSYSTEM_NAME`)으로 찾으므로 다른 번역 단위가 형식을 볼 일이 없다(내부 연결, 호출처마다 NOLINT 가 필요 없다).
 * @param id 정적 이름 · 서브시스템 이름을 만드는 식별자입니다.
 * @code
 *     SW_MODULE_SHARED_ASSET_CACHE( Crops, CropCatalog, SW_KIT_API, AssetTypeDesc::makePackData( CropCatalog::kDataType, AssetTypeLoader::of<CropCatalog>() ) );
 * @endcode
 */
#define SW_MODULE_SHARED_ASSET_CACHE( id, AssetType, ExportMacro, ... )                                      \
    SW_SHARED_ASSET_CACHE_TYPE( id, AssetType, ExportMacro, __VA_ARGS__ );                                   \
    namespace                                                                                                \
    {                                                                                                        \
        class SharedAssetCacheSubsystem_##id final : public ::sw::SharedAssetCacheSubsystem<AssetType>       \
        {                                                                                                    \
        public:                                                                                              \
            SW_SUBSYSTEM_NAME( "SharedAssetCache." #id, ::sw::SharedAssetCacheType<AssetType>::kMemoryTag ); \
        };                                                                                                   \
    }                                                                                                        \
    SW_MODULE_SUBSYSTEM( Engine, SharedAssetCacheSubsystem_##id, SharedAssetCacheSubsystem_##id )
