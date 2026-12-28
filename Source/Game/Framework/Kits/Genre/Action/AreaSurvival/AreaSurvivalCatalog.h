/**
 * @file AreaSurvivalCatalog.h
 * @brief 구역 생존(생존 경쟁 장르) 한 판의 데이터(`*.areasurvival.xml`)입니다. 지역 · 야생 동물 · 장비 · 금지 구역 일정을 읽습니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 장비가 들어가는 칸입니다. */
    ENUM()
    enum class SurvivalGearSlot : uint8
    {
        Weapon = 0,
        Armor,
        Food, ///< 장착하지 않고 먹는다
    };

    /** @brief 무기 종류입니다. 숙련도는 종류마다 쌓입니다. */
    ENUM()
    enum class SurvivalWeaponType : uint8
    {
        Fist = 0,
        Blade,
        Spear,
        Bow,
    };

    /** @brief 지역 하나입니다. */
    REFLECT()
    struct SurvivalAreaDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _y{ 0.0f };
        PROPERTY( Min = 1.0 )
        float32 _radius{ 12.0f };
        PROPERTY( Min = 0 )
        int32 _chestCount{ 4 };
        PROPERTY( Required )
        hashed_string _lootTable{}; ///< 상자가 굴리는 표
        PROPERTY( Required )
        hashed_string _gatherItem{}; ///< 채집하면 얻는 재료
    };

    /** @brief 야생 동물 · 보스 하나입니다. */
    REFLECT()
    struct SurvivalWildlifeDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _area{};
        PROPERTY( Min = 1.0 )
        float32 _health{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _attack{ 10.0f };
        PROPERTY( Min = 0.0 )
        float32 _range{ 2.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _attackInterval{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _appear{}; ///< 판이 열리고 처음 나오기까지
        PROPERTY( Min = 1.0, Units = s )
        Duration _respawn{ Duration::fromSeconds( 60 ) };
        PROPERTY( Min = 0 )
        int32 _experience{ 10 }; ///< 잡은 무기의 숙련 경험치
        PROPERTY( Required )
        hashed_string _lootTable{};
    };

    /** @brief 장비 · 음식 하나입니다. id 는 아이템 id 와 같습니다. */
    REFLECT()
    struct SurvivalGearDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        SurvivalGearSlot _slot{ SurvivalGearSlot::Weapon };
        PROPERTY()
        SurvivalWeaponType _weapon{ SurvivalWeaponType::Fist };
        PROPERTY( Min = 0.0 )
        float32 _attack{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _health{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _range{ 0.0f }; ///< 0 이면 맨손 사거리
        PROPERTY( Min = 0.0 )
        float32 _heal{ 0.0f };
    };

    /** @brief 금지 구역 일정 한 줄입니다. id 는 지역 id 입니다. */
    REFLECT()
    struct SurvivalRestrictionDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.0, Units = s )
        Duration _at{};
    };

    /** @brief 루트 `<AreaSurvivalCatalog>` 의 속성(판 규칙)입니다. */
    REFLECT()
    struct SurvivalRulesDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 2, Max = 8 )
        int32 _teamCount{ 4 };
        PROPERTY( Min = 1, Max = 3 )
        int32 _teamSize{ 2 };
        PROPERTY( Min = 1.0 )
        float32 _health{ 300.0f };
        PROPERTY( Min = 0.0 )
        float32 _attack{ 12.0f };
        PROPERTY( Min = 0.1 )
        float32 _range{ 2.0f };
        PROPERTY( Min = 0.1 )
        float32 _speed{ 6.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _attackInterval{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _restrictedGrace{ Duration::fromSeconds( 15 ) }; ///< 금지 구역에서 버티는 시간(판 전체에서 합산)
        PROPERTY( Min = 1 )
        int32 _experiencePerLevel{ 10 }; ///< 무기 숙련 한 단계의 경험치
        PROPERTY( Min = 0.0 )
        float32 _masteryBonus{ 0.1f }; ///< 숙련 한 단계마다 늘어나는 공격력 비율
    };

    /**
     * @class AreaSurvivalCatalog
     * @brief `<AreaSurvivalCatalog teamCount="4" …><Area …/><Wild …/><Gear …/><Restrict …/></AreaSurvivalCatalog>` 를 읽습니다.
     */
    class SW_KIT_API AreaSurvivalCatalog : public XMLCatalog<AreaSurvivalCatalog>
    {
        friend class XMLCatalog<AreaSurvivalCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. */
        SW_PACK_CATALOG_TYPE( areasurvival );

        AreaSurvivalCatalog();

        const SurvivalRulesDef&                    getRules() const { return _rules; }
        const GameCatalog<SurvivalAreaDef>&        getAreas() const { return _areaCatalog; }
        const GameCatalog<SurvivalWildlifeDef>&    getWildlife() const { return _wildCatalog; }
        const GameCatalog<SurvivalGearDef>&        getGear() const { return _gearCatalog; }
        const GameCatalog<SurvivalRestrictionDef>& getRestrictions() const { return _restrictCatalog; }

    private:
        static constexpr const utf8* kXMLRootName = "AreaSurvivalCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        XMLCatalogFieldList<AreaSurvivalCatalog> _elementRows{};
        SurvivalRulesDef                         _rules;
        GameCatalog<SurvivalAreaDef>             _areaCatalog{ _elementRows.add<&AreaSurvivalCatalog::_areaCatalog>( "Area" ) };
        GameCatalog<SurvivalWildlifeDef>         _wildCatalog{ _elementRows.add<&AreaSurvivalCatalog::_wildCatalog>( "Wild" ) };
        GameCatalog<SurvivalGearDef>             _gearCatalog{ _elementRows.add<&AreaSurvivalCatalog::_gearCatalog>( "Gear" ) };
        GameCatalog<SurvivalRestrictionDef>      _restrictCatalog{ _elementRows.add<&AreaSurvivalCatalog::_restrictCatalog>( "Restrict" ) };
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, AreaSurvivalCatalog );
} // namespace sw
