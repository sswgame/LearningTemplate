/**
 * @file ItemStackList.h
 * @brief 아이템 id 와 개수의 값 목록입니다. 레시피 재료, 전리품, 퀘스트 보상, 출하 대기, 도시 물자가 함께 씁니다.
 * @details 슬롯, 무게, 꾸미기, 소유권을 가진 가방은 `Inventory` 이다. 이 클래스는 "아이템 몇 개" 라는 값일 뿐이어서 슬롯이 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ValidationContext;
    class XMLNode;
    struct ItemDef;

    /**
     * @struct ItemStack
     * @brief 값 목록의 원소입니다. 아이템 하나와 그 개수를 담으며 인스턴스 상태는 없습니다. 가방의 슬롯 하나는 `InventorySlot` 입니다.
     */
    struct ItemStack
    {
        hashed_string _itemID{};
        int32         _count{ 0 };
    };

    /** @brief 데이터 파일의 아이템 줄(`<… item count/>`)입니다. 레시피의 `<In|Tool|Out>` 과 퀘스트 보상의 `<Item>` 이 함께 읽는다. 읽은 줄은 `ItemStackList` 에 더한다. */
    REFLECT()
    struct SW_GAME_API ItemStackParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _item{}; ///< 재료 · 도구 · 결과 · 보상은 모두 아이템이다(요리 · 연금술 물건도 아이템 카탈로그 항목)
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
    };

    /** @brief 데이터 파일의 음식 줄(`<Food item stamina/>`)입니다. 농장 주민과 거점 일꾼이 먹으면 기력이 그만큼 찹니다. */
    REFLECT()
    struct SW_GAME_API ItemStaminaDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Min = 1 )
        int32 _stamina{ 1 };
    };

    /**
     * @class ItemStackList
     * @brief 같은 아이템은 한 원소로 합치고, 개수가 0 이 되면 원소를 지웁니다. 순서는 처음 추가한 순서입니다.
     * @details 슬롯이나 무게 같은 장르 규칙은 이 클래스에 추가하지 않는다. 그런 규칙은 `Inventory` 와 `GridInventory` 가 담당한다. 원소가 몇 개뿐인 목록이라 찾기는 앞에서부터 순회한다.
     */
    class SW_GAME_API ItemStackList
    {
    public:
        ItemStackList();

        /** @brief 추가하고 true 를 반환합니다. id 가 비었거나 개수가 0 이하이거나 더하면 int32 를 넘으면(오류 로그) 그대로 두고 false 입니다. */
        bool addItem( const hashed_string& itemID, int32 count );
        /** @brief 뺍니다. 모자라면 빼지 않고 false 를 반환합니다. */
        [[nodiscard]] bool removeItem( const hashed_string& itemID, int32 count );
        /** @brief @p cost 의 아이템을 모두 뺍니다(재료 묶음 치르기). 하나라도 모자라면 아무것도 빼지 않고 false 입니다. @p cost 는 이 목록이 아니어야 합니다. */
        [[nodiscard]] bool tryRemoveAll( const ItemStackList& cost );
        /** @brief 이 목록의 @p count 개를 @p target 으로 옮깁니다. 모자라거나 받는 쪽 개수가 넘치면 둘 다 그대로 두고 false 를 반환합니다. */
        [[nodiscard]] bool moveItemTo( ItemStackList& target, const hashed_string& itemID, int32 count );
        void               clear() { _listStack.clear(); }

        int32 getItemCount( const hashed_string& itemID ) const;
        bool  hasItem( const hashed_string& itemID, int32 count = 1 ) const { return getItemCount( itemID ) >= count; }
        /** @brief 모든 아이템 개수의 합입니다. */
        int32 getTotalCount() const;
        /** @brief @p other 와 아이템 종류 · 개수가 모두 같은지 반환합니다. 추가한 순서는 보지 않습니다. */
        bool hasSameItems( const ItemStackList& other ) const;
        bool isEmpty() const { return _listStack.empty(); }
        /** @brief 가지고 있는 아이템 id 목록입니다. 처음 추가한 순서입니다. */
        void                     getItemIDs( vector<hashed_string>& outListItem ) const;
        const vector<ItemStack>& getItems() const { return _listStack; }
        /** @brief @p node 의 자식 `<pChildName item count/>`(`ItemStackParams`)를 더합니다. 깨진 줄은 넣지 않고 오류는 @p context 에 남으며 false 입니다. */
        [[nodiscard]] bool readLines( const XMLNode& node, const utf8* pChildName, ValidationContext& context );

        /**
         * @brief 아이템을 이름 순으로 씁니다. 같은 목록이면 추가한 순서와 상관없이 같은 바이트가 나옵니다.
         *        `writeState` 가 쓴 바이트로 목록을 복원합니다. 데이터가 깨졌으면 false 를 반환하고 목록은 바뀌지 않습니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        ItemStack* findStack( const hashed_string& itemID );

    private:
        vector<ItemStack> _listStack;
    };
} // namespace sw
