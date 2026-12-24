/**
 * @file LawCatalog.h
 * @brief 장르 공용 법 데이터입니다. 범죄, 지역의 법 집행 · 구금 규칙, 수배 단계별 추적을 담습니다.
 *        `LawState` 와 `CustodyState` 가 읽습니다. 자기 파일(`*.law.xml`)로 읽거나, 게임 키트의 카탈로그가 품고 자기 원소 읽기를 넘깁니다(`WesternCatalog`).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 범죄 한 종류입니다. */
    REFLECT()
    struct LawCrimeDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.0, Units = s )
        Duration _reportTime{ Duration::fromSeconds( 15 ) }; ///< 시민 목격자가 신고하기까지 걸리는 시간. 보안관은 그 자리에서 신고한다
        PROPERTY( Min = 0 )
        int32 _bounty{ 5 }; ///< 신고되면 그 지역 현상금에 더하는 금액
        PROPERTY( Min = 0 )
        int32 _wanted{ 1 }; ///< 신고되면 오르는 수배 단계
        PROPERTY()
        int32 _reputation{ 0 }; ///< 저지르면 바뀌는 평판(목격과 상관없이 게임이 적용한다)
    };
} // namespace sw

namespace sw
{
    /** @brief 지역(주, 마을) 하나의 법 집행 · 구금 규칙입니다. */
    REFLECT()
    struct LawRegionDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.1, Units = s )
        Duration _wantedCooldown{ Duration::fromSeconds( 60 ) }; ///< 법에 보이지 않고 이 시간이 지나면 수배 단계가 하나 내려간다
        PROPERTY( Min = 1.0 )
        float32 _disguiseScale{ 2.0f }; ///< 변장(옷 바꾸기)하면 수배가 이 배수만큼 빨리 식는다
        PROPERTY( Min = 0.0 )
        float32 _maskedBountyScale{ 0.5f }; ///< 복면을 쓰고 저지른 범죄의 현상금 배율(얼굴을 못 봤다)
        PROPERTY( Min = 0 )
        int32 _bountyDecayPerDay{ 0 }; ///< 하루마다 줄어드는 현상금
        PROPERTY( Min = 1 )
        int32 _maxWanted{ 5 };
        PROPERTY( Name = "ignores" )
        vector<hashed_string> _listIgnoredCrime{}; ///< 이 지역에서는 죄가 아닌 범죄(엘더스크롤 · 킹덤 컴의 지역별 법)
        PROPERTY( Min = 1 )
        int32 _bountyPerJailDay{ 25 }; ///< 형기 하루로 치는 현상금
        PROPERTY( Min = 1 )
        int32 _maxJailDays{ 7 }; ///< 형기 상한
        PROPERTY( Min = 1.0 )
        float32 _bailScale{ 1.5f }; ///< 남은 형기의 현상금에 곱한 값이 보석금이다
        PROPERTY()
        hashed_string _escapeCrime{}; ///< 탈옥하면 신고되는 범죄(비우면 현상금이 늘지 않는다)
    };
} // namespace sw

namespace sw
{
    /** @brief 수배 단계에 따른 보안관 추적입니다. */
    REFLECT()
    struct LawPursuitDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _name{};
        PROPERTY( Min = 1 )
        int32 _level{ 1 }; ///< 이 수배 단계 이상이면 적용한다
        PROPERTY( Min = 0 )
        int32 _lawmen{ 2 }; ///< 보내는 보안관 수
        PROPERTY()
        bool _bShootOnSight{ false }; ///< 보낸 보안관이 플레이어를 보는 동안 쏜다(피해는 게임이 준다)
        PROPERTY()
        bool _bBountyHunter{ false }; ///< 현상금 사냥꾼이 쫓는다: 숨어도 수배가 식지 않고(`LawState::update`), 현상금을 내야 풀린다(`LawState::payBounty`)
    };
} // namespace sw

namespace sw
{
    /** @brief `<LawCatalog>` 루트 속성입니다. */
    REFLECT()
    struct LawCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _currency{}; ///< 현상금 · 보석금을 치르는 화폐
    };
} // namespace sw

namespace sw
{
    /**
     * @class LawCatalog
     * @brief 법 데이터 한 벌입니다. 형식은 다음과 같습니다.
     * @code
     *     <LawCatalog currency="Dollar">
     *       <Crime id="theft" bounty="25" wanted="1" reportTime="20" reputation="-20"/>
     *       <Region id="town" wantedCooldown="60" maxWanted="5" ignores="poaching" bountyPerJailDay="25" maxJailDays="7" bailScale="1.5" escapeCrime="jailbreak"/>
     *       <Pursuit level="1" name="Search" lawmen="2"/>
     *     </LawCatalog>
     * @endcode
     */
    class SW_GAME_API LawCatalog : public XMLCatalog<LawCatalog>
    {
        friend class XMLCatalog<LawCatalog>;

    public:
        /** @brief 이 데이터 종류입니다(등록은 `LawCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). */
        static constexpr AssetTypeDef kAssetType = AssetTypeDef::makePackData( "law", {} );

        LawCatalog();

        const LawCrimeDef*  findCrime( const hashed_string& id ) const { return _crimeCatalog.find( id ); }
        const LawRegionDef* findRegion( const hashed_string& id ) const { return _regionCatalog.find( id ); }
        /** @brief 수배 단계 @p wantedLevel 의 추적을 반환합니다(그 단계 이하에서 가장 높은 것). 0이거나 없으면 nullptr 을 반환합니다. */
        const LawPursuitDef* findPursuit( int32 wantedLevel ) const;
        hashed_string        getCurrency() const { return _currency; }

        // 법 데이터를 품는 카탈로그가 자기 원소 표에서 넘기는 읽기다. 다 읽은 뒤 `finishLoad` 를 부른다.
        [[nodiscard]] bool loadCrime( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool loadRegion( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool loadPursuit( const XMLNode& node, ValidationContext& context );
        /** @brief 읽기를 마칩니다. 추적을 단계 순서로 놓고, 지역이 가리키는 탈옥 범죄가 있는지 봅니다. */
        void finishLoad( ValidationContext& context );
        void setCurrency( const hashed_string& currency ) { _currency = currency; }

    private:
        static constexpr const utf8* kXMLRootName = "LawCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        GameCatalog<LawCrimeDef>  _crimeCatalog;
        GameCatalog<LawRegionDef> _regionCatalog;
        vector<LawPursuitDef>     _listPursuit; ///< 낮은 단계부터
        hashed_string             _currency;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, LawCatalog );
} // namespace sw
