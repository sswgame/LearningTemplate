/**
 * @file AssetTypeAutoRegister.h
 * @brief 에셋 종류의 정적 등록자 `AssetTypeAutoRegister` 와 등록 줄 `SW_ASSET_TYPE` 입니다. 등록 줄을 쓰는 .cpp 만 include 한다.
 * @details 표(`AssetTypeRegistry.h`)는 에셋 참조 · 씬 헤더가 끌어오므로 등록자를 그 헤더에 두지 않고 여기로 뗀다. 등록자 틀은 `StaticAutoRegister.h` 만 읽고,
 *          목록 본문(`RegistrationList.h`)은 올리기를 정의하는 `AssetTypeRegistry.cpp` 가 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Registry/StaticAutoRegister.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"

namespace sw
{
    /**
     * @brief `SW_ASSET_TYPE` 가 두는 정적 등록자입니다. 정의는 사본으로 들어, 등록 줄이 더한 경로 규칙 · 로더가 등록자와 수명이 같습니다.
     * @details 올리고 내리는 때는 `StaticAutoRegister` 를 따른다. 모듈 이미지의 등록자는 모듈 등록이 붙이고 떼므로, 핫 리로드는 옛 종류를 뗀 뒤 새 종류를 붙인다.
     *          만들 때 바로 올리면 새 이미지의 같은 이름이 거절 목록에 남고, 옛 이미지는 언로드가 미뤄져(`DeferredLibraryUnloadQueue`) 표가 옛 로더를 계속 가리킨다.
     *          표는 프로세스 값이고 게임 모듈을 올리기 전의 쿠킹(`HeadlessSubsystem::runCookTask`)은 게임 · 키트 종류를 보지 못한다. 쿠킹이 알아야 하는 합성 규칙은 데이터에 둔다(`Content/engine/resource/settings/data_catalog_inheritance.xml`).
     */
    class SW_API AssetTypeAutoRegister
    {
    public:
        explicit AssetTypeAutoRegister( const AssetTypeDesc& def, source_location site = source_location::current() ) noexcept; // 정적 등록자 계약(`StaticAutoRegisterSite`)
        AssetTypeAutoRegister( const AssetTypeAutoRegister& )            = delete;
        AssetTypeAutoRegister& operator=( const AssetTypeAutoRegister& ) = delete;

    private:
        /** @brief 표에 올리고 그 등록을 소유하는 구독을 돌려줍니다. 막힌 등록도 거절 목록에 두므로 늘 산 구독이다(풀리면 거절 목록에서도 뺀다). */
        static Subscription subscribeType( const AssetTypeDesc* pDef );

        AssetTypeDesc                            _def;
        StaticAutoRegister<const AssetTypeDesc*> _autoRegister; ///< 정의 다음에 만들어 정의보다 먼저 사라진다
    };
} // namespace sw

/**
 * @brief 에셋 종류를 등록합니다(정의를 가진 기능의 .cpp, 파일 범위). @p id 는 정적 이름을 만드는 식별자이고, 나머지는 `AssetTypeDesc` 값입니다(템플릿 인자의 쉼표가 들어가도 된다).
 * @details 모든 구성(Shipping 포함)에 남습니다 — Shipping 은 모듈을 통째로 링크합니다(`sw_link_whole_archive_internal`). 예:
 * @code
 *     SW_ASSET_TYPE( Texture, Texture2D::kAssetType );
 *     SW_ASSET_TYPE( UIScale, AssetTypeDesc::makeDataFile( "uiscale", AssetTypeDesc::PathRule{ {}, {}, "ui_scale.xml" }, AssetTypeLoader::of<UIScaleSettings>() ) );
 * @endcode
 *          공유 캐시가 있는 종류는 이 줄 대신 캐시 등록 줄을 쓴다(`SharedAssetCacheSubsystem.h`).
 */
#define SW_ASSET_TYPE( id, ... )                                           \
    static const ::sw::AssetTypeAutoRegister sw_assetTypeAutoRegister_##id \
    {                                                                      \
        __VA_ARGS__                                                        \
    }
