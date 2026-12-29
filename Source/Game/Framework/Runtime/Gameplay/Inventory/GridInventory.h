/**
 * @file GridInventory.h
 * @brief 격자 인벤토리입니다(바이오하자드 4 의 가방, 타르코프, 디아블로). 아이템이 w × h 셀을 차지하고 회전할 수 있으며, 빈 위치를 찾아 넣고, 옮기고, 겹칩니다.
 * @details 아이템의 크기와 겹침 수는 델리게이트(`ShapeDelegate`)로 물어본다. 그래서 특정 카탈로그 종류에 의존하지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;

    /** @brief 격자 아이템의 모양입니다. 회전하지 않았을 때의 가로 × 세로 셀 수와, 한 위치에 겹칠 수 있는 개수를 담습니다. */
    struct GridItemShape
    {
        int32 _width{ 1 };
        int32 _height{ 1 };
        int32 _maxStack{ 1 };
    };

    /** @brief 격자에 놓인 아이템 하나입니다. `_x` 와 `_y` 는 왼쪽 위 셀의 좌표입니다. 리플렉션 구조체 — 가방의 상태 칸(`vector`)이 원소로 싣는다. */
    REFLECT()
    struct GridItem
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _itemID{};
        PROPERTY( Min = 1 )
        uint32 _instanceID{ 0 }; ///< 놓을 때 받는 번호(1 부터, 다시 쓰지 않음). 0 은 `GridInventory::kNoInstance`
        PROPERTY( Min = 1 )
        int32 _count{ 0 };
        PROPERTY( Min = 0 )
        int32 _quality{ 0 }; ///< 이 묶음의 품질(`InventorySlot::_quality`). 품질이 다른 묶음과는 겹치지 않는다
        PROPERTY()
        int32 _x{ 0 };
        PROPERTY()
        int32 _y{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bRotated{ SW_FALSE }; ///< 회전하면 가로와 세로가 바뀐다
    };

    /**
     * @class GridInventory
     * @brief 셀마다 차지한 아이템 번호를 보관합니다. 아이템 모양(크기, 겹침)은 `initialize` 에 넘긴 델리게이트로 물어봅니다.
     * @details 빈 위치 찾기는 회전하지 않은 채로 위쪽 줄의 왼쪽부터 먼저 찾고, 없으면 회전해서 같은 순서로 찾는다. 그래서 같은 상태에서는 항상 같은 위치가 나온다.
     *          넣기는 같은 아이템의 덜 찬 위치를 먼저 채우고, 남는 것을 새 위치에 둔다. 빼기는 모두 있을 때만 빼며, 나중에 놓은 위치부터 뺀다.
     */
    REFLECT()
    class SW_GAME_API GridInventory
    {
    public:
        REFLECT_BODY();

        /** @brief 아이템 id 로 모양을 얻는 함수입니다. 알 수 없는 아이템이면 false 를 반환하고, 그 아이템은 놓을 수 없습니다. */
        using ShapeDelegate = Delegate<bool( const hashed_string& itemID, GridItemShape& outShape )>;

        static constexpr int32  kMaxSide    = 256; ///< 한 변의 칸 수 상한. 깨진 저장이 큰 격자를 잡지 못하게 한다
        static constexpr uint32 kNoInstance = 0;   ///< 아이템 번호 없음(빈 셀). 번호는 1 부터 나간다

        GridInventory();

        /** @brief 칸 수가 1 미만이거나 `kMaxSide` 를 넘으면 오류를 남기고 false 입니다(조용히 1 로 맞추지 않습니다). */
        [[nodiscard]] bool initialize( const ShapeDelegate& shapeLookup, int32 width, int32 height );
        void               clear();
        /**
         * @brief 격자 크기를 바꿉니다(가방 장착 · 구매). 새 격자 밖에 걸친 것은 빈 자리로 옮깁니다. 크기가 범위 밖이거나 다 옮길 자리가 없으면 아무것도 바꾸지 않고 false 입니다.
         * @details 타르코프 · 바이오하자드 4 의 가방 교체처럼 아이템을 버리지 않는다.
         */
        [[nodiscard]] bool resize( int32 width, int32 height );

        /** @brief 이 아이템을 이 위치와 방향으로 놓을 수 있는지 판정합니다. @p ignoreInstanceID 의 셀은 빈 것으로 취급합니다(옮기기에 씁니다). */
        bool canPlace( const hashed_string& itemID, int32 x, int32 y, bool bRotated, uint32 ignoreInstanceID = kNoInstance ) const;
        /** @brief 빈 위치를 찾습니다. 회전하지 않은 쪽을 먼저, 위에서 아래로, 왼쪽에서 오른쪽으로 찾습니다. */
        [[nodiscard]] bool tryGetFreeSpot( const hashed_string& itemID, int32& outX, int32& outY, bool& outbRotated ) const;
        /** @brief 이 위치에 새로 놓습니다. 겹치지 않으며, 받은 번호를 반환합니다. 못 놓으면(품질이 음수인 것도) 없음입니다. */
        optional<uint32> placeItem( const hashed_string& itemID, int32 count, int32 x, int32 y, bool bRotated, int32 quality = 0 );
        /** @brief 넣고 넣은 개수를 반환합니다. 품질이 같은 덜 찬 위치를 먼저 채우고, 남으면 빈 위치에 둡니다. 위치가 모자라면 일부만 넣습니다. */
        int32 addItem( const hashed_string& itemID, int32 count, int32 quality = 0 );
        /** @brief @p count 개가 모두 있으면 뺍니다. 나중에 놓은 위치부터 뺍니다. */
        [[nodiscard]] bool removeItem( const hashed_string& itemID, int32 count );
        /** @brief 한 위치에서 @p count 개까지 빼고 뺀 개수를 반환합니다. 개수가 0 이 되면 그 위치가 비워집니다. */
        int32 takeFromInstance( uint32 instanceID, int32 count );
        /** @brief 옮깁니다. 방향도 바꿀 수 있습니다. 목적지가 막혀 있으면 그대로 두고 false 를 반환합니다. */
        [[nodiscard]] bool moveItem( uint32 instanceID, int32 x, int32 y, bool bRotated );

        /** @brief 셀을 차지한 아이템 번호입니다. 셀이 비었거나 격자 밖이면 비어 있습니다. */
        optional<uint32>        findInstanceAt( int32 x, int32 y ) const;
        const GridItem*         findInstance( uint32 instanceID ) const;
        int32                   getItemCount( const hashed_string& itemID ) const;
        bool                    hasItem( const hashed_string& itemID, int32 count = 1 ) const { return getItemCount( itemID ) >= count; }
        int32                   countFreeCells() const;
        const vector<GridItem>& getItems() const { return _listItem; }
        int32                   getWidth() const { return _topology._width; }
        int32                   getHeight() const { return _topology._height; }

        /**
         * @brief 아이템(id, 번호, 개수, 위치, 회전 여부), 다음 번호, 크기를 리플렉션 상태 칸으로 씁니다. 모양 조회 함수는 `initialize` 가 받은 것이므로 저장하지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 복원합니다. 셀은 싣지 않고 아이템을 다시 놓아 만듭니다 — 모르는 아이템 · 격자 밖 · 겹침 · 같은 번호면 false 를 반환하고 상태는 바뀌지 않습니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        [[nodiscard]] bool            tryGetShape( const hashed_string& itemID, GridItemShape& outShape ) const;
        [[nodiscard]] optional<int32> findItemIndex( uint32 instanceID ) const;
        void                          computeFootprint( const GridItemShape& shape, bool bRotated, int32& outWidth, int32& outHeight ) const;
        /** @brief 사각형이 격자 안이고 그 셀이 비었거나 @p ignoreInstanceID 의 것이면 true 입니다. */
        [[nodiscard]] bool isAreaFree( int32 x, int32 y, int32 width, int32 height, uint32 ignoreInstanceID ) const;
        void               fillItemCells( const GridItem& item, uint32 value );
        void               removeItemAt( size_t itemIndex );

    private:
        PROPERTY( RuntimeState )
        vector<GridItem> _listItem{}; ///< 놓은 순서
        PROPERTY( Transient )
        vector<uint32> _listCell; ///< 셀마다 차지한 번호(`kNoInstance` 면 빔), 줄 단위로 나열. 아이템에서 나오는 값이라 싣지 않는다
        ShapeDelegate  _shapeLookup;
        PROPERTY( RuntimeState )
        GridTopology _topology{}; ///< 격자의 너비, 높이, 셀 번호 계산(상태는 제 값 코덱 `GridTopology::serializeState` 로 크기만 싣는다)
        PROPERTY( RuntimeState, Min = 1 )
        uint32 _nextInstanceID{ 1 }; ///< 저장 칸이라 `IDAllocator` 대신 값으로 든다
    };
} // namespace sw
