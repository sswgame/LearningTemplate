/**
 * @file StorageVault.h
 * @brief 개인 · 계정 공유 창고입니다. 탭(가방 한 벌)을 여러 개 두고 돈을 내고 늘립니다.
 * @details 탭은 `Inventory` 그대로라 내구도 · 꾸미기 같은 개체 상태가 남습니다. 칸 수를 바꾸지 않고 탭을 더해 늘립니다. 계정 공유는 같은 객체를 여러 캐릭터가 쓰는 것입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ItemCatalog;
    class Wallet;

    /** @brief 창고 조작의 결과입니다. */
    ENUM()
    enum class StorageResult : uint8
    {
        Ok = 0,
        NotOwned,       ///< 가방 · 창고의 그 칸에 그만큼 없다
        NoRoom,         ///< 받는 쪽에 자리가 없다
        TabLimit,       ///< 탭을 더 늘릴 수 없다
        NotEnoughMoney, ///< 탭 값이 모자라다
        Count,
    };

    /**
     * @class StorageVault
     * @brief 창고 하나입니다. 카탈로그는 빌리므로 창고보다 오래 살아야 합니다. 첫 탭 하나로 시작합니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API StorageVault
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 창고의 크기 · 확장 값입니다. */
        struct Desc
        {
            hashed_string _currency{};
            int64         _tabPrice{ 0 };
            int32         _slotsPerTab{ 1 };
            int32         _maxTabs{ 1 };
        };

        static constexpr StateFormatDesc kStateFormat{ "STVT" };

        StorageVault( const ItemCatalog& catalog, const Desc& desc );

        /** @brief 가방 칸 @p bagSlot 에서 @p count 개를 창고에 맡깁니다. 실패하면 아무것도 바뀌지 않습니다. */
        StorageResult deposit( Inventory& bag, int32 bagSlot, int32 count );
        /** @brief 탭 @p tab 의 칸 @p slot 에서 @p count 개를 가방으로 꺼냅니다. 실패하면 아무것도 바뀌지 않습니다. */
        StorageResult withdraw( Inventory& bag, int32 tab, int32 slot, int32 count );
        /** @brief 조각을 모두 창고에 넣거나 하나도 넣지 않습니다(배송 · 우편의 도착지). */
        [[nodiscard]] StorageResult receive( const vector<InventorySlot>& listPiece );
        /** @brief 탭을 하나 삽니다. */
        StorageResult buyTab( Wallet& wallet );

        int32            getTabCount() const { return static_cast<int32>( _listTab.size() ); }
        const Inventory& getTab( int32 tab ) const { return _listTab[static_cast<size_t>( tab )]; }
        /** @brief 탭 @p tab 을 가방으로 받는 규칙(가게 · 제작)에 넘길 때 씁니다. */
        Inventory& getTab( int32 tab ) { return _listTab[static_cast<size_t>( tab )]; }
        int32      getItemCount( const hashed_string& itemID ) const;

        /** @brief 탭 수와 탭마다의 내용을 씁니다. 설정(`Desc`)은 생성자가 받은 것이라 싣지 않습니다. */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief 앞 탭부터 조각 하나를 넣습니다. 어느 탭에도 통째로 안 들어가면 false 입니다. */
        static bool placePiece( vector<Inventory>& inoutListTab, const InventorySlot& piece );

    private:
        vector<Inventory>  _listTab;
        Desc               _desc;
        const ItemCatalog* _pCatalog;
    };
} // namespace sw
