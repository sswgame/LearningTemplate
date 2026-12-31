/**
 * @file HousingFurnitureState.h
 * @brief 놓인 가구의 쓰임(보관함 내용 · 좌석 · 침대 휴식)입니다. 조명 상태는 배치(`HousingPlacement::_bSwitchedOn`)가 갖는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Kits/Feature/World/Housing/HousingLayout.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/StorageVault.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Inventory;
    class ItemCatalog;
    class StateIO;

    /** @brief 가구 쓰기 · 넣기 · 꺼내기 · 제작의 결과입니다. `Ok` 가 아니면 아무것도 바뀌지 않았습니다. */
    ENUM()
    enum class HousingUseResult : uint8
    {
        Ok = 0,
        UnknownPlacement,
        NotFurniture, ///< 그 일을 하는 가구가 아니다
        NotInRoom,    ///< 침대는 닫힌 방 안에 있어야 쉰다
        Refused,      ///< 가방 · 보관함 · 제작이 거절했다
        ServerOnly,   ///< 네트워크 클라이언트는 가구를 쓰지 못한다
        NotResident,  ///< 그 이름의 입주 NPC 가 지금 살고 있지 않다
    };

    /**
     * @class HousingFurnitureState
     * @brief 부지 하나의 가구 상태입니다. 치우면 안 되는 것(내용 있는 보관함 · 앉은 좌석)은 레이아웃에 잠금으로 알립니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API HousingFurnitureState
    {
    public:
        REFLECT_BODY( DevReflect );
        HousingFurnitureState();

        void clear();
        /**
         * @brief 가구를 씁니다 — 조명은 켜고 끄고, 좌석은 앉거나 일어나고, 침대는 @p today 부터 쉬고, 보관함 · 작업대는 쓸 수 있다고만 답합니다.
         * @details shortcut: 연 보관함 · 작업대를 보여 주는 화면이 없어 넣기 · 꺼내기 · 제작은 부지 API 를 직접 부른다. 하우징 UI 를 만들 때 연 가구를 여기에 기억한다.
         */
        HousingUseResult use( HousingLayout& layout, uint32 placementID, int32 today );
        /** @brief 가방의 @p itemID @p count 개를 보관함에 넣습니다(한 가방 칸에 든 만큼까지). */
        HousingUseResult deposit( HousingLayout& layout, const ItemCatalog& items, uint32 placementID, Inventory& bag, const hashed_string& itemID, int32 count );
        /** @brief 보관함의 @p itemID @p count 개를 가방으로 꺼냅니다(한 보관함 칸에 든 만큼까지). */
        HousingUseResult withdraw( HousingLayout& layout, uint32 placementID, Inventory& bag, const hashed_string& itemID, int32 count );

        uint32 getSeatPlacement() const { return _seatPlacementID; }
        /** @brief 휴식 버프가 @p today 부터 남은 날 수입니다(없으면 0). */
        int32 getRestedDays( int32 today ) const { return _restedUntilDay > today ? _restedUntilDay - today : 0; }
        /** @brief 모든 보관함에 든 물건 수입니다. */
        int32 getStoredItemCount() const;

        /**
         * @brief 휴식 날짜와 내용 있는 보관함을 싣습니다(좌석은 싣지 않는다). @p layout 은 먼저 읽혀 있어야 합니다.
         * @param pItems 보관함을 다시 지을 아이템 표입니다. 보관함이 있는데 없으면 실패입니다.
         */
        void serializeFurniture( StateIO& io, HousingLayout& layout, const ItemCatalog* pItems );

    private:
        /** @brief 보관함 하나입니다. */
        REFLECT( DevReflect )
        struct Chest
        {
            REFLECT_BODY( DevReflect );
            StorageVault _vault;
            uint32       _placementID{ 0 };
        };

        Chest*       findChest( uint32 placementID );
        static bool  isEmpty( const Chest& chest );
        static Chest makeChest( const ItemCatalog& items, const HousingLayout& layout, const HousingPartDef& part, uint32 placementID );
        /** @brief 앉은 좌석과 내용 있는 보관함을 레이아웃의 잠금으로 다시 알립니다. */
        void syncLocks( HousingLayout& layout ) const;

    private:
        vector<Chest> _listChest;
        uint32        _seatPlacementID;
        int32         _restedUntilDay;
    };
} // namespace sw
