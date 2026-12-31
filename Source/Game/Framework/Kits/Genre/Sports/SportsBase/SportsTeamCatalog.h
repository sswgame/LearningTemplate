/**
 * @file SportsTeamCatalog.h
 * @brief 스포츠 팀 표(`*.sportsteams.xml`)입니다. 팀마다 색과 선수 줄, 선수마다 능력치를 읽습니다.
 * @details 능력치 이름은 종목이 정한다(농구 shooting · handling, 축구 pace · tackling). 표는 이름을 모르고, 종목이 경기를 열 때 제 이름으로 거른다(`validateTeam`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 선수 한 명의 정의입니다. */
    REFLECT()
    struct SportsPlayerDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{}; ///< 사람 이름이라 번역하지 않는다
        PROPERTY( Name = "Stats" )
        StatBlock _stats{}; ///< 0 .. 1
    };

    /** @brief 팀 하나의 정의입니다. 앞 줄의 선수부터 나온다. */
    REFLECT()
    struct SportsTeamDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{}; ///< 팀 이름이라 번역하지 않는다
        PROPERTY( Required )
        SRGBColor _color{};
        PROPERTY( XMLForm = Repeated, Name = "Player" )
        vector<SportsPlayerDef> _listPlayer{};
    };

    /**
     * @class SportsTeamCatalog
     * @brief `<SportsTeamCatalog><Team id="…" name="…" color="…"><Player name="…"><Stats …/></Player></Team></SportsTeamCatalog>` 를 읽습니다.
     */
    class SW_KIT_BASE_API SportsTeamCatalog : public GameCatalog<SportsTeamDef, XMLCatalog<SportsTeamCatalog>>
    {
        friend class XMLCatalog<SportsTeamCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. */
        SW_PACK_CATALOG_TYPE( sportsteams );

        SportsTeamCatalog();
        SportsTeamCatalog( const SportsTeamCatalog& )            = delete;
        SportsTeamCatalog& operator=( const SportsTeamCatalog& ) = delete;
        SportsTeamCatalog& operator=( SportsTeamCatalog&& )      = default;

        /**
         * @brief 팀 @p team 이 @p playerCount 명을 내보낼 수 있고, 그 선수마다 @p listStatName 의 능력치를 0 .. 1 로 모두 적었는지 봅니다. 틀린 것마다 @p context 에 오류를 적고 false 입니다.
         * @details 없는 능력치는 0 으로 읽혀 말없이 가장 못하는 선수가 되므로 빠짐도 오류다.
         */
        [[nodiscard]] static bool validateTeam( const SportsTeamDef& team, int32 playerCount, vector_reference<const utf8* const> listStatName, ValidationContext& context );

    private:
        static constexpr const utf8* kXMLRootName = "SportsTeamCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadTeam( const XMLNode& node, ValidationContext& context );
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_BASE_API_EXTERN_TEMPLATE, SportsTeamCatalog );
} // namespace sw
