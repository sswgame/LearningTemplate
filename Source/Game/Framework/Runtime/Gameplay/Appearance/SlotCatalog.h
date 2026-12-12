/**
 * @file SlotCatalog.h
 * @brief 슬롯 테이블입니다. 장비 슬롯의 이름과 받는 종류, 아이템이 차지하는 슬롯 그룹(로브는 상의와 하의, 양손 무기는 두 손)을 담습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;
    struct XMLSourceText;

    /** @brief 슬롯 하나입니다. 테이블의 순서가 해석 순서입니다. */
    REFLECT()
    struct SW_GAME_API AppearanceSlotDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        hashed_string _accept{}; ///< 받는 `ItemDef::_equipSlot` 종류. 비어 있으면 슬롯 이름과 같다
    };
} // namespace sw

namespace sw
{
    /** @brief 슬롯 점유 그룹입니다. 이 점유를 가진 외형은 자기 슬롯 외에 나머지 슬롯도 차지하고, 그 슬롯의 장비를 가립니다. */
    REFLECT()
    struct SW_GAME_API SlotOccupancyDef
    {
        REFLECT_BODY();

        vector<hashed_string> _listSlot{}; ///< `slots="a,b"` — 이름 목록은 손으로 푼다
        PROPERTY( Required )
        hashed_string _id{};
    };
} // namespace sw

namespace sw
{
    /**
     * @class SlotCatalog
     * @brief `<SlotCatalog><Slot name="Head"/><Slot name="MainHand" accept="Weapon"/><Occupancy id="TwoHanded" slots="MainHand,OffHand"/></SlotCatalog>` 형식으로 읽습니다.
     * @details `makeEquipmentLayout` 이 `Equipment::initialize` 에 넘길 슬롯 문자열을 만든다. 그래서 게임플레이 슬롯과 외형 슬롯이 한 테이블에서 나온다.
     */
    class SW_GAME_API SlotCatalog
    {
    public:
        /** @brief @p source 는 그 파일의 경로와 원문이다. 표가 원소 이름 오류에 `경로:줄:` 을 단다. */
        [[nodiscard]] bool load( const XMLNode& root, ValidationContext& context, const XMLSourceText& source );
        void               clear();

        [[nodiscard]] optional<int32>    findSlotIndex( const hashed_string& slot ) const { return _slotCatalog.findIndex( slot ); }
        bool                             hasSlot( const hashed_string& slot ) const { return findSlotIndex( slot ).has_value(); }
        const SlotOccupancyDef*          findOccupancy( const hashed_string& id ) const { return _occupancyCatalog.find( id ); }
        const vector<AppearanceSlotDef>& getSlots() const { return _slotCatalog.getAll(); }
        /** @brief `"Head,Body,MainHand:Weapon"` 형식의 문자열입니다. `Equipment::initialize` 에 그대로 넘깁니다. */
        string makeEquipmentLayout() const;

    private:
        GameCatalog<AppearanceSlotDef, GameCatalogNoBase, &AppearanceSlotDef::_name> _slotCatalog{}; ///< 읽은 순서가 해석 순서이고 인덱스가 슬롯 번호다
        GameCatalog<SlotOccupancyDef>                                                _occupancyCatalog{};
    };
} // namespace sw
