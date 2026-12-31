/**
 * @file Inventory.h
 * @brief 슬롯 인벤토리입니다. 겹치기, 무게 한도, 슬롯 옮기기, 나누기, 정렬, 내구도를 다룹니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/CustomizationValueSet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemOptionDef.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/EvolutionDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ItemCatalog;
    class ItemStackList;
    struct InventoryRules;
    template <typename T>
    class ScopedRollback;

    /**
     * @brief 인벤토리 칸의 낱값 목록입니다 — 값 하나를 더하면 여기 한 줄이다. 멤버 선언 · 같음 판정(`InventorySlot::isSameContent`) · 상태 코덱(`Inventory::serializeSlot`) ·
     *        최소 바이트(`InventorySlot::kValueStateBytes`)가 이 목록에서 나온다.
     * @details 칸은 형식 · 이름 · 초기값 · 상태에 실리는 바이트 수(이름은 4)다. 적은 차례가 상태 바이트의 차례다. 겹침 규칙에 드는지(`hasInstanceState` · `copyInstanceState`)는 값의 뜻이라
     *          그 함수에 적는다. 목록(뗀 부품 · 끼운 것 · 부옵션 · 진화 기록)과 꾸미기는 원소 코덱이 따로라 손으로 싣는다.
     */
    // clang-format off
#define SW_INVENTORY_SLOT_VALUE_LIST( X ) \
    X( hashed_string, _itemID,           {},       4 ) \
    X( int32,         _count,            { 0 },    4 ) \
    X( int32,         _quality,          { 0 },    4 ) /* 이 묶음의 품질(수확 등급, 0 은 보통). 조건이 읽는 값은 아이템 정의의 하한과 견준 `ItemDef::computeQuality` 다 */ \
    X( float32,       _durability,       { 0.0f }, 4 ) /* 닳는 아이템에만 쓴다(겹치지 않음) */ \
    X( float32,       _damage,           { 0.0f }, 4 ) /* 맞아서 입은 외형 피해(0..1). 내구도와 별개로 쌓으며, 외형 피해 단계는 둘 중 큰 쪽을 따른다 */ \
    X( int32,         _enhanceLevel,     { 0 },    4 ) /* 강화 단계(0 은 강화 전) */ \
    X( int32,         _enhanceFailCount, { 0 },    4 ) /* 지난 성공 뒤로 강화에 실패한 수(`EnhanceLevelDef::computeChance`) */ \
    X( uint64,        _instanceID,       { 0 },    8 ) /* 서버 원장의 장비 개체 id(`item.<id>-<16 진>`). 0 이면 서버 개체가 아니다. 상태는 서버가 원본이라 `ItemWorkshop` 이 바꾸지 않는다 */
    // clang-format on

    /**
     * @brief 슬롯 하나에 담긴 내용입니다.
     * @details 인스턴스 상태(꾸미기 값, 피해, 떨어져 나간 부품)는 그 아이템 하나를 따라다닌다. 세이브와 네트워크도 이 슬롯을 그대로 싣는다.
     *          인스턴스 상태가 있는 아이템은 같은 id 와 겹치지 않는다(`hasInstanceState`).
     *          겹침 키는 id 와 품질이다(`isStackOf`). 스타듀 밸리는 같은 작물도 품질이 다르면 다른 칸에 쌓고 언리얼 Lyra 는 아이템 인스턴스마다 값을 들어 인스턴스 단위로 가른다 —
     *          수확 등급은 묶음 전체가 같은 값이라 개체 상태로 두면 한 칸에 하나씩만 들어가므로 키에 넣어 같은 품질끼리만 겹친다.
     */
    REFLECT( DevReflect )
    struct InventorySlot
    {
        REFLECT_BODY( DevReflect );

        /**
         * @brief 어빌리티 칸에 끼운 아이템 하나입니다. 가방 묶음의 겹침 키(id · 품질)를 지녀, 빼면 끼우기 전과 같은 묶음으로 돌아갑니다.
         * @details 개체 상태는 싣지 않는다 — 개체 상태가 있는 것은 끼우지 못한다(`ItemWorkshop::evaluateSocket`). 칸에 넣고 빼는 길은 `InventorySlot::replaceSocketed` 하나다.
         */
        REFLECT( DevReflect )
        struct SocketedItem
        {
            REFLECT_BODY( DevReflect );
            hashed_string _itemID{};
            int32         _quality{ 0 }; ///< 끼우기 전 묶음의 품질(`InventorySlot::_quality`)

            bool isEmpty() const { return _itemID.empty(); }
            bool operator==( const SocketedItem& other ) const { return _itemID == other._itemID && _quality == other._quality; }
        };

        /** @brief 장비 하나가 가질 수 있는 어빌리티 칸의 상한입니다(`ItemDef::_listSocket`). */
        static constexpr uint32 kMaxSockets = 8;
        /** @brief 낱값(`SW_INVENTORY_SLOT_VALUE_LIST`)이 상태에 쓰는 바이트의 합입니다. */
#define SW_INVENTORY_SLOT_VALUE_BYTES( type, name, initial, stateBytes ) +stateBytes
        static constexpr uint32 kValueStateBytes = 0 SW_INVENTORY_SLOT_VALUE_LIST( SW_INVENTORY_SLOT_VALUE_BYTES );
#undef SW_INVENTORY_SLOT_VALUE_BYTES

        vector<hashed_string> _listDetachedPart{}; ///< 맞아서 떨어져 나간 외형 부품 이름(모자가 날아감, 갑옷 판이 깨짐)
        vector<SocketedItem>  _listSocketed{};     ///< 어빌리티 칸에 끼운 아이템(칸 번호 순서, 빈 칸은 빈 것). 뒤의 빈 것은 지운다(`replaceSocketed`)
        vector<RolledOption>  _listRoll{};         ///< 굴려 붙은 부옵션(`ItemDef::_listChoice`). id 가 능력치 이름이다
        EvolutionRecord       _evolution{};        ///< 진화를 되돌릴 앞 아이템 id. 뗀 채로는 겹치지 않는다
#define SW_INVENTORY_SLOT_VALUE_MEMBER( type, name, initial, stateBytes ) type name initial;
        SW_INVENTORY_SLOT_VALUE_LIST( SW_INVENTORY_SLOT_VALUE_MEMBER )
#undef SW_INVENTORY_SLOT_VALUE_MEMBER

        bool isEmpty() const { return _count <= 0; }
        /** @brief 서버 원장의 장비 개체면 true 입니다. 로컬에서 쓰거나 옮기거나 버리면 다음 지갑 반영이 되살리므로(복제) 그런 길은 모두 거절합니다. 장착 · 칸 이동만 됩니다. */
        bool isServerItem() const { return _instanceID != 0; }
        /** @brief 로컬에서 쓰고 꺼낼 수 있는 @p itemID 칸이면 true 입니다(서버 개체 제외). 세기 · 꺼내기 · 소비가 이 판정 하나를 봅니다. */
        bool isLocalItem( const hashed_string& itemID ) const { return _itemID == itemID && isServerItem() == false; }
        /** @brief 겹치면 잃게 되는 인스턴스 상태가 있으면 true 입니다. */
        bool hasInstanceState() const { return _instanceID != 0 || _customization.isEmpty() == false || _listDetachedPart.empty() == false || _listSocketed.empty() == false || _enhanceLevel > 0 || _enhanceFailCount > 0 || _damage > 0.0f || _listRoll.empty() == false || _evolution.canRevert(); }
        /** @brief 아이템 @p itemID 의 품질 @p quality 묶음을 더 쌓을 수 있는 칸이면 true 입니다. 넣기 · 옮기기 · 정렬 · 자리 판정이 이 겹침 규칙 하나를 봅니다(개수 상한은 부르는 쪽). */
        bool isStackOf( const hashed_string& itemID, int32 quality ) const { return _itemID == itemID && _quality == quality && hasInstanceState() == false; }
        /** @brief @p other 와 한 칸으로 합칠 수 있으면 true 입니다(`isStackOf`). */
        bool canStackWith( const InventorySlot& other ) const { return other.hasInstanceState() == false && isStackOf( other._itemID, other._quality ); }
        /** @brief id · 개수 · 품질 · 개체 상태가 모두 같으면 true 입니다. 낱값은 목록(`SW_INVENTORY_SLOT_VALUE_LIST`)이 견주고, 목록 · 꾸미기는 여기 적는다(바깥에서 칸을 나열하지 않는다). */
        bool isSameContent( const InventorySlot& other ) const
        {
#define SW_INVENTORY_SLOT_VALUE_SAME( type, name, initial, stateBytes ) name == other.name&&
            const bool bSameValues = SW_INVENTORY_SLOT_VALUE_LIST( SW_INVENTORY_SLOT_VALUE_SAME ) true;
#undef SW_INVENTORY_SLOT_VALUE_SAME
            const bool bSameLists = _evolution._listPastForm == other._evolution._listPastForm && _listDetachedPart == other._listDetachedPart && _listSocketed == other._listSocketed && _listRoll == other._listRoll;
            return bSameValues && bSameLists && _customization.isEquivalent( other._customization );
        }
        /** @brief 겹침 키(id · 품질)와 개수는 두고 개체 상태(내구도 · 피해 · 뗀 부품 · 끼운 것 · 강화 단계 · 실패 누적 · 부옵션 · 진화 기록 · 꾸미기)만 @p source 에서 옮깁니다. */
        void copyInstanceState( const InventorySlot& source )
        {
            _listDetachedPart = source._listDetachedPart;
            _listSocketed     = source._listSocketed;
            _listRoll         = source._listRoll;
            _enhanceLevel     = source._enhanceLevel;
            _enhanceFailCount = source._enhanceFailCount;
            _evolution        = source._evolution;
            _durability       = source._durability;
            _damage           = source._damage;
            _instanceID       = source._instanceID;
            _customization    = source._customization; // 슬롯이 지킨 값이라 판이 찍혀 있다
        }

        /** @brief 어빌리티 칸 @p socket 에 끼운 것입니다. 비었으면 빈 것입니다. */
        SocketedItem getSocketed( int32 socket ) const { return 0 <= socket && socket < static_cast<int32>( _listSocketed.size() ) ? _listSocketed[static_cast<size_t>( socket )] : SocketedItem{}; }
        /**
         * @brief 어빌리티 칸 @p socket(0 이상 `kMaxSockets` 미만)에 가방 묶음 @p gem 하나를 끼우고, 그 칸에 있던 것을 한 개짜리 묶음으로 돌려줍니다(없었으면 빈 칸).
         * @details @p gem 이 비었으면 빼기만 한다. 칸에는 @p gem 의 겹침 키(id · 품질)가 남고 나온 묶음은 그 키를 그대로 지닌다 — id 만 적는 길이 없어 끼웠다 뺀 묶음의 품질이 바뀌지 않는다.
         *          끼운 것이 하나도 없으면 목록이 빈다. 칸 번호가 범위 밖이면 아무것도 끼우지 않고 @p gem 을 그대로 돌려준다.
         */
        [[nodiscard]] InventorySlot replaceSocketed( int32 socket, const InventorySlot& gem )
        {
            if ( socket < 0 || socket >= static_cast<int32>( kMaxSockets ) )
                return gem;
            if ( socket >= static_cast<int32>( _listSocketed.size() ) )
                _listSocketed.resize( static_cast<size_t>( socket ) + 1 );
            const InventorySlot previous                 = makeSocketedPiece( _listSocketed[static_cast<size_t>( socket )] );
            _listSocketed[static_cast<size_t>( socket )] = gem.isEmpty() ? SocketedItem{} : SocketedItem{ gem._itemID, gem._quality };
            while ( _listSocketed.empty() == false && _listSocketed.back().isEmpty() )
            {
                _listSocketed.pop_back();
            }
            return previous;
        }
        /** @brief 끼운 것을 모두 한 개짜리 묶음으로 @p outListPiece 에 덧붙입니다(분해 · 파괴 · 조합이 가방에 돌려주는 것). 이 칸의 목록은 그대로다. */
        void appendSocketedPieces( vector<InventorySlot>& outListPiece ) const
        {
            for ( const SocketedItem& socketed : _listSocketed )
            {
                if ( socketed.isEmpty() == false )
                    outListPiece.push_back( makeSocketedPiece( socketed ) );
            }
        }

        /** @brief 아이템 인스턴스의 꾸미기 값(염색, 부착물, 변형)입니다. 뜻은 외형 스키마가 정하고, 값이 있으면 쓴 스키마 판이 찍혀 있다. */
        const CustomizationValueSet& getCustomization() const { return _customization; }
        /**
         * @brief 꾸미기 값을 바꿉니다. 값이 있는데 스키마 판을 찍지 않은 집합은 받지 않고 false 입니다.
         * @details 슬롯은 세이브 · 네트워크에 그대로 실린다 — 판 없는 값이 실리면 다음 실행은 "쓴 때의 판" 이 아니라 "읽는 때의 판" 으로 읽는다. 스키마를 아는 입구
         *          (`CustomizationSchemaDef::applyValue` · `migrate` · `normalize`)가 찍은 집합만 들어오게 해, 쓰는 쪽(`Inventory::serializeSlot`)이 판 없는 값을 만날 수 없다.
         */
        [[nodiscard]] bool setCustomization( const CustomizationValueSet& values )
        {
            if ( values.isEmpty() == false && values.getSchemaVersion().has_value() == false )
                return false;
            _customization = values;
            return true;
        }

        /** @brief 상태 코덱입니다(`Inventory::serializeSlot`). 슬롯 하나를 상태 칸(`PROPERTY( RuntimeState )`)으로 든 형식이 값 코덱으로 싣는다(`StateIO::findStateValue`). */
        void serializeState( StateIO& io );

    private:
        /** @brief 끼운 것 @p socketed 가 가방으로 돌아갈 때의 한 개짜리 묶음입니다. 빈 것이면 빈 칸입니다. */
        static InventorySlot makeSocketedPiece( const SocketedItem& socketed )
        {
            InventorySlot piece;
            if ( socketed.isEmpty() )
                return piece;
            piece._itemID  = socketed._itemID;
            piece._count   = 1;
            piece._quality = socketed._quality;
            return piece;
        }

    private:
        CustomizationValueSet _customization{};
    };

    /**
     * @class Inventory
     * @brief 정한 수의 슬롯에 아이템을 담습니다. 아이템 정의(겹침, 무게, 내구도)는 카탈로그에서 읽습니다. 카탈로그는 소유하지 않고 참조만 하므로 인벤토리보다 오래 살아 있어야 합니다.
     * @details 넣기는 같은 아이템이 있는 슬롯부터 채우고, 그다음 빈 슬롯으로 넘어간다. 무게 한도(0 이면 없음)를 넘는 만큼은 들어가지 않는다.
     *          빼기는 모두 있을 때만 뺀다. 제작이나 거래가 반쯤 실패한 상태로 남지 않게 하기 위해서다. 상태가 바뀔 때마다 `getRevision` 이 늘어나므로 화면 갱신에 쓴다.
     *          넘침 목록(`getOverflow`): 슬롯 수를 줄인 패치 뒤의 세이브처럼 담을 자리가 없는 아이템을 버리지 않고 든다. 세이브에 실리고, 자리가 나면 `moveOverflowToSlots` 가
     *          빈 슬롯으로 돌려받으며, UI 는 `takeOverflow` 로 꺼내 간다 — 게임들이 넘친 보상을 우편함 · 보관함(Destiny Postmaster, WoW 우편)으로 보내는 자리다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API Inventory
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 서버 개체 하나가 로컬에서 닳은 양입니다. 원장에는 아직 적히지 않았다(`Inventory::takeServerWear`). */
        struct ServerWear
        {
            uint64  _instanceID{ 0 };
            float32 _wear{ 0.0f };
        };

        static constexpr StateFormatDesc kStateFormat{ "INVT" };

        /**
         * @brief 빈 슬롯 @p slotCount 개의 가방을 만듭니다. 카탈로그는 빌리므로 가방보다 오래 살아야 한다 — 아이템 정의가 없는 판은 줄 없는 카탈로그를 준다(겹침 수 1).
         * @details 슬롯 수나 최대 무게가 음수이면 오류를 남기고 멈춥니다(조용히 0 으로 맞추지 않습니다). 데이터 칸의 범위(`PROPERTY( Min )`)가 음수를 거르므로 만들 수 없는 경우가 아니라 부르는 쪽의 결함이다.
         */
        Inventory( const ItemCatalog& catalog, int32 slotCount, float32 maxWeight = 0.0f );
        /** @brief 최대 무게가 음수이면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool setMaxWeight( float32 maxWeight );
        /**
         * @brief 칸 수를 바꿉니다(가방 장착 · 구매 · 성장). 줄어서 밖에 남은 것은 빈 칸으로 옮기고, 남으면 넘침 목록에 둡니다. 음수는 false 입니다.
         * @details 칸 제한이 꺼진 가방(`applyRules`)은 칸 수가 내용에 따라 늘어나므로 아무것도 바꾸지 않고 true 입니다.
         */
        [[nodiscard]] bool resize( int32 slotCount );
        /** @brief 게임이 데이터로 켜고 끈 규칙(칸 제한 · 무게 제한 · 내구도 · 과적 허용치)을 겁니다. 설정이라 세이브에 싣지 않습니다. 넘침 목록에 남은 것은 자리가 나면 돌려받습니다. */
        void applyRules( const InventoryRules& rules );
        /** @brief 칸 @p slot 의 꾸미기 값을 바꿉니다(읽은 세이브의 값을 지금 스키마 판으로 올린 것). 칸이 없거나 비었거나 판을 찍지 않은 값이면 false 입니다. */
        [[nodiscard]] bool setSlotCustomization( int32 slot, const CustomizationValueSet& values );
        /** @brief 찬 칸 @p slot 의 개체 상태만 @p item 의 것으로 바꿉니다(`InventorySlot::copyInstanceState` — 끼우기 · 강화). 빈 칸이면 false 입니다. */
        [[nodiscard]] bool setSlotInstance( int32 slot, const InventorySlot& item );
        /** @brief 빈 칸 @p slot 에 @p item 을 그대로 둡니다(`takeFromSlot` 으로 잠깐 뺀 것을 같은 자리에 되돌릴 때). 칸이 없거나 차 있으면 false 입니다. */
        [[nodiscard]] bool restoreSlot( int32 slot, const InventorySlot& item );

        /** @brief 넣고, 넣은 개수를 반환합니다. 슬롯이나 무게가 모자라면 일부만 넣습니다. @p quality(0 이상)는 이 묶음의 품질이고 품질이 다른 칸에는 쌓지 않습니다. */
        int32 addItem( const hashed_string& itemID, int32 count, int32 quality = 0 );
        /** @brief @p count 개가 모두 들어갈 자리가 있을 때만 넣고 true 를 반환합니다(`hasRoomFor` 를 보고 `addItem`). 자리가 모자라면 가방은 그대로이고 false 입니다. */
        [[nodiscard]] bool tryAddItem( const hashed_string& itemID, int32 count, int32 quality = 0 );
        /** @brief 슬롯 하나(내구도 포함)를 통째로 넣습니다. 모두 들어갔으면 true 입니다. */
        [[nodiscard]] bool addStack( const InventorySlot& stack );
        /**
         * @brief 조각을 모두 넣거나 하나도 넣지 않습니다(조각마다 `addStack`). 하나라도 자리가 없으면 넣기 전 가방으로 되돌리고 false 입니다.
         * @details 결과 · 돌려줌 · 되산 조각처럼 여럿을 한 번에 받는 거래가 쓴다. 조각마다 따로 자리를 보면 앞 조각이 뒤 조각의 자리를 먹어 나머지가 버려진다.
         */
        [[nodiscard]] bool addStacks( const vector<InventorySlot>& listStack );
        /**
         * @brief `addStacks` 와 같되 되돌림은 부르는 쪽이 이미 쥔 이 가방의 @p outerRollback 이 맡습니다. 실패하면 앞 조각이 든 채 false 이고, 부르는 쪽이 확정하지 않고 돌아가면 가방 전체가 되돌아갑니다.
         * @details 재료를 꺼내고 결과를 넣는 거래(제작 · 되사기 · 장비 바꾸기)는 가방을 한 번 떠 두고 있어, 안쪽이 사본을 한 번 더 뜨지 않게 한다. 되돌림 객체를 인자로 받아 쥐지 않은 호출이 이 길을 타지 못한다.
         */
        [[nodiscard]] bool addStacks( const vector<InventorySlot>& listStack, const ScopedRollback<Inventory>& outerRollback );
        /** @brief `addStack` 으로 넣고, 자리가 없으면 넘침 목록에 둡니다(버릴 수 없는 아이템 — 불러오기가 벗긴 장비). */
        void addStackOrOverflow( const InventorySlot& stack );
        /**
         * @brief @p count 개가 모두 있으면 소비(파괴)합니다. 품질이 낮은 칸부터, 같은 품질은 뒤쪽 슬롯부터 빼고 개체 상태는 버립니다. 모자라면 아무것도 빼지 않고 false 입니다.
         * @details 탄약 · 열쇠 · 재료 · 씨앗 · 기부처럼 사라지는 쓰임에만 쓴다. 옮기거나 되돌릴 수 있는 거래(판매 · 제작 대기열 · 상자)는 `takeItem` 조각을 `addStack` 으로 돌려준다 — id 로 다시 넣으면 닳은 장비가 새것이 된다(Lyra `ConsumeItemsByDefinition`).
         *          품질을 가리지 않는 소비가 좋은 묶음을 먼저 태우지 않게 낮은 품질부터 쓴다(레시피의 태그 재료와 같은 차례, 스타듀 밸리의 요리 재료). 받는 쪽이 품질을 읽는 길은 조각째 옮기거나(출하 — `takeItem`) 받는 쪽의 점수로 칸을 고른다(선물 · 품평회 — `findBestSlot`).
         */
        [[nodiscard]] bool consumeItem( const hashed_string& itemID, int32 count );
        /**
         * @brief `consumeItem` 과 같이 빼되, 뺀 것을 슬롯 조각(내구도 · 꾸미기 · 뗀 부품째)으로 @p outListTaken 에 덧붙입니다. 모자라면 아무것도 빼지 않고 false 입니다.
         * @details 되돌릴 수 있는 거래(제작 대기열의 취소)는 이 조각을 `addStack` 으로 그대로 돌려준다 — id 로 다시 넣으면 닳은 장비가 새것이 된다(Lyra 는 아이템 인스턴스를 옮긴다).
         */
        [[nodiscard]] bool takeItem( const hashed_string& itemID, int32 count, vector<InventorySlot>& outListTaken );
        /**
         * @brief `addStack` 으로 넣은 조각 @p stack 을 도로 뺍니다(넣기를 되돌릴 때). 내용이 같은 것이 그 수만큼 없으면 아무것도 빼지 않고 false 입니다.
         * @details 겹치는 아이템(닳지 않고 개체 상태가 없다)은 id 와 품질이 같고 개체 상태가 없는 칸(`InventorySlot::isStackOf`)에서 수만큼 뺀다. 닳는 아이템과 개체 상태가 있는 것은 상태까지 같은 칸에서만 뺀다 —
         *          같은 id 의 다른 개체(닳은 정도 · 강화가 다른 것)를 빼지 않고, 넣은 뒤 닳았거나 바뀐 것은 이미 쓴 것으로 본다. 서버 개체는 빼지 않는다.
         */
        [[nodiscard]] bool removeStack( const InventorySlot& stack );
        /**
         * @brief @p itemID 하나를 먼저 쓰고 @p action 을 부릅니다. @p action 이 false 면 뺀 칸에 돌려놓습니다. 아이템이 없으면 부르지 않습니다.
         * @details 아이템을 써야 하는 저장(킹덤 컴의 구원의 슈납스, 잉크 리본): 저장 내용에 이미 빠진 상태가 실려야 하므로 먼저 쓴다.
         *          빼는 칸은 `findLastSlot` 이고 칸 번호를 쥐고 되돌린다 — `addStack` 으로 돌리면 비워진 칸 대신 앞쪽 빈 칸으로 간다.
         */
        [[nodiscard]] bool consumeForAction( const hashed_string& itemID, const Delegate<bool()>& action );
        /** @brief 슬롯에서 @p count 개까지 빼고 뺀 것을 반환합니다. */
        InventorySlot takeFromSlot( int32 slot, int32 count );
        /** @brief 슬롯을 옮깁니다. 같은 아이템이면 합치고(넘치면 남김), 다른 아이템이면 서로 바꿉니다. */
        [[nodiscard]] bool moveSlot( int32 fromSlot, int32 toSlot );
        /** @brief 슬롯에서 @p count 개를 떼어 빈 슬롯에 둡니다. 둔 슬롯의 번호를 반환하고, 못 하면 없음입니다. */
        optional<int32> splitSlot( int32 slot, int32 count );
        /** @brief 분류, 희귀도(높은 것 먼저), id 순으로 정렬하고, 겹칠 수 있는 것은 합칩니다. */
        void sortSlots();
        /**
         * @brief 슬롯의 내구도를 깎습니다. 0 이 되어 부서졌으면 true 이고, 그 슬롯은 비워집니다.
         * @details 서버 개체는 0 이 되어도 칸에 남고 늘 false 입니다(원장이 가진 것이라 로컬이 없앨 수 없고, 작업장에서 고친다). 닳은 양은 `takeServerWear` 로 넘어간다.
         */
        bool reduceSlotDurability( int32 slot, float32 amount );
        /** @brief 지난번에 가져간 뒤로 서버 개체가 닳은 양을 가져갑니다(개체마다 하나). 온라인 쪽이 서버에 보고합니다. 세이브에는 싣지 않는다. */
        [[nodiscard]] vector<ServerWear> takeServerWear();
        /** @brief 슬롯의 내구도를 아이템의 최대(`ItemDef::_maxDurability`)까지 채웁니다(숫돌 · 수리). 늘었으면 true 입니다. */
        bool restoreSlotDurability( int32 slot, float32 amount );
        /** @brief 슬롯과 넘침 목록을 비웁니다. */
        void clear();

        /** @brief 담을 자리가 없어 넘친 아이템입니다(세이브에 실린다). */
        const vector<InventorySlot>& getOverflow() const { return _listOverflow; }
        /** @brief 넘침 목록의 아이템을 빈 슬롯으로 돌려받습니다(인스턴스 상태째, 앞에서부터). 돌려받은 수를 반환합니다. */
        int32 moveOverflowToSlots();
        /** @brief 넘침 목록의 @p index 번째를 꺼냅니다(UI 가 바닥에 떨어뜨리거나 보관함으로 옮긴다). 없는 번호면 빈 슬롯입니다. */
        InventorySlot takeOverflow( int32 index );

        /** @brief 로컬에서 쓸 수 있는 @p itemID 개수입니다. 서버 개체(`InventorySlot::isServerItem`)는 세지 않습니다(`takeItem` 도 빼지 않는다). */
        int32 getItemCount( const hashed_string& itemID ) const;
        bool  hasItem( const hashed_string& itemID, int32 count = 1 ) const { return getItemCount( itemID ) >= count; }
        bool  hasItems( const ItemStackList& items ) const;
        /** @brief 품질 @p quality 인 @p count 개가 모두 들어갈 공간(슬롯과 무게)이 있는지 판정합니다. */
        bool hasRoomFor( const hashed_string& itemID, int32 count, int32 quality = 0 ) const;
        /** @brief 그 아이템이 든 첫 슬롯입니다. 없으면 비어 있습니다. */
        optional<int32> findFirstSlot( const hashed_string& itemID ) const;
        /**
         * @brief @p itemID 가 든 칸(서버 개체 제외) 가운데 @p score( 칸의 품질 ) 가 가장 높은 슬롯입니다. 점수가 같으면 품질이 낮은 칸, 품질도 같으면 뒤쪽 칸입니다. 없으면 비어 있습니다.
         * @details 받는 쪽이 묶음의 품질을 읽는 길(선물 · 품평회)이 건넬 칸이다. 점수는 받는 쪽이 그 품질에 매기는 값(취향 점수 · 통과 여부)이라 같은 결과를 내는 묶음 가운데 가장 낮은 품질이 나간다 —
         *          뒤쪽 칸부터 꺼내면 보통 묶음이 좋은 묶음을 가려 맞출 수 있는 품질 조건을 놓치고, 품질이 가장 높은 칸을 꺼내면 품질을 읽지 않는 상대에게도 좋은 묶음이 나간다.
         *          받을지를 정한 뒤에 `takeFromSlot` 으로 뺀다(꺼냈다 돌려놓으면 다른 칸으로 간다). 품질을 읽지 않고 사라지는 쓰임은 `consumeItem` 이 낮은 품질부터 쓴다.
         */
        template <typename TScore>
        optional<int32> findBestSlot( const hashed_string& itemID, const TScore& score ) const
        {
            optional<int32> best;
            int32           bestScore = 0;
            for ( size_t index = _listSlot.size(); index > 0; --index )
            {
                const InventorySlot& slot = _listSlot[index - 1];
                if ( slot.isEmpty() || slot.isLocalItem( itemID ) == false )
                    continue;
                // 뒤쪽 칸부터 훑으며 더 나을 때만 바꾸므로 점수 · 품질이 같으면 뒤쪽 칸이 남는다
                const int32 slotScore = score( slot._quality );
                const bool  bLower    = best.has_value() && slotScore == bestScore && slot._quality < _listSlot[static_cast<size_t>( *best )]._quality;
                const bool  bBetter   = best.has_value() == false || slotScore > bestScore || bLower;
                if ( bBetter == false )
                    continue;
                best      = static_cast<int32>( index - 1 );
                bestScore = slotScore;
            }
            return best;
        }
        /** @brief `removeStack( stack )` 이 덜어 낼 수 있는 수입니다(@p stack 의 수는 보지 않는다). 창고처럼 보통 묶음만 받는 곳이 받을 수 있는 수를 미리 보인다. */
        int32                countRemovable( const InventorySlot& stack ) const;
        int32                countEmptySlots() const;
        float32              computeWeight() const;
        float32              getMaxWeight() const { return _maxWeight; }
        int32                getSlotCount() const { return static_cast<int32>( _listSlot.size() ); }
        const InventorySlot& getSlot( int32 slot ) const { return _listSlot[static_cast<size_t>( slot )]; }
        /** @brief 범위 안이고 비지 않은 칸입니다. 아니면 nullptr 입니다(명령 · 거래가 받은 칸 번호를 거르는 한 곳). */
        const InventorySlot* findFilledSlot( int32 slot ) const;
        /** @brief @p count(1 이상)개 이상 든 칸입니다. 아니면 nullptr 입니다(팔기 · 맡기기 · 보내기가 칸과 수를 함께 거른다). */
        const InventorySlot* findSlotWithCount( int32 slot, int32 count ) const;
        uint32               getRevision() const { return _revision; }
        /** @brief 개정 번호를 @p previous 보다 크게 잇습니다. 같은 주인이 가방을 새로 만들면 번호가 1 로 돌아가, 번호로 "바뀌었나" 를 보는 화면이 앞에 본 값과 같은 번호를 만날 수 있다. */
        void continueRevisionAfter( uint32 previous ) { _revision = _revision > previous ? _revision : previous + 1; }
        /** @brief 이 가방 한 벌의 정체성입니다. (정체성, 개정 번호)가 같으면 내용이 같다 — 사본 · 대입은 새 정체성을 받으므로 주소가 같아도 다른 가방이 같은 번호로 오지 않는다. */
        const IdentityToken& getIdentity() const { return _identity._token; }
        const ItemCatalog&   getCatalog() const { return *_pCatalog; }

        /**
         * @brief 최대 무게와 슬롯별 아이템, 개수, 내구도, 외형 피해, 꾸미기 값, 떨어진 부품을 씁니다. 카탈로그는 생성자가 받은 것이므로 저장하지 않습니다.
         *        넘침 목록과 저장한 슬롯 수도 싣습니다. 읽을 때는 저장된 슬롯 수로 읽어 지금 슬롯 수에 맞춥니다 — 늘었으면 새 슬롯은 비고, 줄었으면 밖의 아이템을
         *        빈 슬롯에 옮기고 남는 것은 넘침 목록으로 받습니다(잃지 않는다, 감사 A-6). 데이터가 깨졌으면 false 를 반환하고 상태는 바뀌지 않습니다.
         */
        SW_DECLARE_STATE_IO();
        /**
         * @brief 슬롯 하나의 상태(이름 · 개수 · 품질 · 내구도 · 피해 · 꾸미기 스키마 판 · 꾸미기 · 뗀 부품 · 강화 단계 · 실패 누적 · 어빌리티 칸의 이름과 품질 · 진화 기록 · 부옵션)입니다. 인벤토리 · 장비 · 제작 대기열의 꺼낸 재료 · 가게의 되사기 · 바닥의 아이템이 같은 형식을 쓴다.
         *        읽다 깨지면 io 가 거절 상태다. 꾸미기 값은 쓴 판 그대로 싣고, 스키마를 아는 쪽(외형 해석 · 염색)이 지금 판으로 올린다(`CustomizationSchemaDef::migrate`).
         * @details 이 모양을 바꾸면 이것이나 `Inventory` 를 품은 상태 형식(INVT · CEQP · AUCT · DLVB · DLVJ · STAL · CRFT · SHOP · STVT · HPLT 와 가방을 든 키트의 게임 모드 상태 · VXSV)이 모두 바뀐다. 배포 뒤에는 그 형식마다 올리기 단계를 더한다(`StateFormatDesc`).
         */
        static void serializeSlot( StateIO& io, InventorySlot& inoutSlot );
        /** @brief 개수 + 조각들(`serializeSlot`)입니다. 조각 묶음을 든 상태(제작 재료 · 되사기 · 소포 · 가판대)가 모두 이 형식을 쓴다. */
        static void serializeSlots( StateIO& io, vector<InventorySlot>& inoutListSlot );
        /** @brief `serializeSlot` 하나의 최소 바이트입니다 — 낱값(`InventorySlot::kValueStateBytes`) + 꾸미기 판(4) + 꾸미기 수 · 부품 수 · 끼운 것 수 · 진화 기록 수 · 부옵션 수(20). 담은 개수를 읽을 때 남은 바이트로 거르는 데 쓴다. */
        static constexpr uint32 kSlotStateMinBytes = InventorySlot::kValueStateBytes + 24;

    private:
        /** @brief 사본 · 대입마다 새 토큰을 받는 정체성입니다(옮김은 토큰을 가져간다). */
        struct Identity
        {
            IdentityToken _token{ IdentityToken::make() };

            Identity() = default;
            Identity( const Identity& )
                : _token{ IdentityToken::make() }
            {
            }
            Identity( Identity&& ) noexcept = default;
            Identity& operator=( const Identity& )
            {
                _token = IdentityToken::make();
                return *this;
            }
            Identity& operator=( Identity&& ) noexcept = default;
        };

        /** @brief @p stack 을 첫 빈 슬롯에 그대로 둡니다. 빈 슬롯이 없으면 false 입니다. */
        bool placeInEmptySlot( const InventorySlot& stack );
        /** @brief `takeItem( itemID, 1 )` 이 꺼낼 슬롯입니다(뒤쪽부터, 서버 개체 제외). 없으면 비어 있습니다. */
        optional<int32> findLastSlot( const hashed_string& itemID ) const;
        /** @brief `takeMatching` 이 덜어 낼 칸을 고르는 차례입니다. */
        ENUM()
        enum class TakeOrder : uint8
        {
            BackFirst,         ///< 뒤쪽 칸부터(꺼낸 조각을 받는 쪽이 품질을 읽는다)
            LowestQualityFirst ///< 품질이 낮은 칸부터, 같은 품질은 뒤쪽 칸부터(품질을 가리지 않는 소비)
        };

        /**
         * @brief 조건 @p matches( 칸 ) 를 지난 칸에서 @p order 차례로 @p count 개를 덜어 냅니다. 모자라면 아무것도 바꾸지 않고 false 입니다.
         * @param pOutListTaken 덜어 낸 조각을 받을 목록입니다(개체 상태째). 필요 없으면 nullptr 입니다.
         */
        template <typename TMatch>
        bool takeMatching( int32 count, const TMatch& matches, vector<InventorySlot>* pOutListTaken, TakeOrder order );
        /** @brief @p listSource 를 칸 @p slotCount 개에 옮깁니다. 밖의 것은 빈 칸으로, 남으면 넘침 목록으로 갑니다. */
        void    fitSlots( vector<InventorySlot>& listSource, size_t slotCount );
        int32   computeWeightRoom( const hashed_string& itemID, int32 count ) const;
        float32 getItemWeight( const hashed_string& itemID ) const;

    private:
        vector<InventorySlot> _listSlot;
        vector<InventorySlot> _listOverflow;   ///< 담을 자리가 없어 넘친 아이템(`getOverflow`)
        vector<ServerWear>    _listServerWear; ///< 아직 가져가지 않은 서버 개체의 마모(`takeServerWear`)
        const ItemCatalog*    _pCatalog;       ///< 생성자가 받은 참조다(복사 · 이동 대입이 되도록 포인터로 든다). 널이 아니다
        float32               _maxWeight;
        float32               _overloadRatio; ///< 무게 한도의 몇 배까지 담을 수 있는지(1 이면 한도까지)
        Identity              _identity;
        uint8                 _bSlotLimit   : 1;
        uint8                 _bWeightLimit : 1;
        uint8                 _bDurability  : 1;
        uint32                _revision;
    };

    inline void InventorySlot::serializeState( StateIO& io )
    {
        Inventory::serializeSlot( io, *this );
    }
} // namespace sw
