/**
 * @file MetroidvaniaTrinketLoadout.h
 * @brief 부적(문양) 장착을 다룹니다. 가진 부적, 슬롯(노치) 비용, 넘겨 끼기(빈 슬롯이 하나라도 있으면 한 번 가능하며 대신 받는 피해 배율이 붙음), 낀 부적 능력치의 합을 관리합니다.
 * @details 할로우 나이트의 부적, 블라스퍼머스의 묵주 구슬, 더 라스트 페이스의 문양이 같은 규칙이다. 부적은 `MetroidvaniaTrinket` 조각이 붙은 공통 아이템이고,
 *          능력치는 그 아이템의 기반 `StatBlock` 이라 이름은 게임이 정한다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    struct MetroidvaniaTrinketFragment;

    class Archive;
    class ItemCatalog;
    class MetroidvaniaCatalog;
    class StatBlock;

    /** @brief 끼기와 벗기의 결과입니다. */
    enum class MetroidvaniaTrinketResult : uint8
    {
        Equipped = 0,
        Overcharmed, ///< 슬롯을 넘겨 꼈다(받는 피해 배율이 붙는다)
        Unequipped,
        UnknownCharm,
        NotOwned,
        AlreadyEquipped,
        NotEquipped,
        NotEnoughNotches
    };

    /**
     * @class MetroidvaniaTrinketLoadout
     * @brief 캐릭터 하나의 부적입니다. 넘겨 끼기는 규칙 `_bAllowOvercharm` 이 켜져 있고, 끼기 전에 쓴 슬롯이 전체보다 적을 때만 됩니다.
     */
    REFLECT()
    class SW_KIT_API MetroidvaniaTrinketLoadout
    {
    public:
        REFLECT_BODY();

        MetroidvaniaTrinketLoadout();

        /**
         * @brief 카탈로그 규칙의 처음 슬롯 수로 시작합니다(가진 것과 낀 것은 비웁니다). 두 카탈로그는 빌려 쓴다.
         * @return 줍는 것(`<Pickup charm>`)이 가리키는 부적이 모두 @p items 에 `MetroidvaniaTrinket` 조각과 함께 있으면 true 입니다. 아니면 오류를 남기고 false 다(판을 열지 않는다).
         */
        [[nodiscard]] bool initialize( const MetroidvaniaCatalog& catalog, const ItemCatalog& items );

        /** @brief 부적을 얻습니다. 새로 얻었으면 true 를 반환합니다. */
        bool grantCharm( const hashed_string& charmID );
        /** @brief 슬롯을 늘립니다(슬롯 조각). */
        void addNotches( int32 count ) { _notchCount += count > 0 ? count : 0; }

        MetroidvaniaTrinketResult equip( const hashed_string& charmID );
        MetroidvaniaTrinketResult unequip( const hashed_string& charmID );

        /** @brief 낀 부적 능력치를 @p outStats 에 더합니다(먼저 비우지 않습니다). */
        void  mergeStats( StatBlock& outStats ) const;
        int32 computeUsedNotches() const;
        bool  isOvercharmed() const { return computeUsedNotches() > _notchCount; }
        /** @brief 넘겨 끼었으면 규칙의 배율을, 아니면 1을 반환합니다. */
        float32 computeDamageTakenScale() const;
        bool    isOwned( const hashed_string& charmID ) const;
        bool    isEquipped( const hashed_string& charmID ) const;

        int32                        getNotchCount() const { return _notchCount; }
        const vector<hashed_string>& getEquipped() const { return _listEquipped; }

        /**
         * @brief 가진 부적, 낀 부적(낀 순서), 슬롯 수를 씁니다. 카탈로그는 `initialize` 에서 받은 것이라 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 카탈로그에 없는 부적이거나 가지지 않은 부적을 끼었거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief 부적 조각입니다. 열지 않았거나 그 아이템에 조각이 없으면 nullptr 입니다. */
        const MetroidvaniaTrinketFragment* findTrinket( const hashed_string& charmID ) const;

    private:
        const MetroidvaniaCatalog* _pCatalog;
        const ItemCatalog*         _pItemCatalog;
        PROPERTY( RuntimeState )
        vector<hashed_string> _listOwned{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listEquipped{}; ///< 낀 순서
        PROPERTY( RuntimeState, Min = 0 )
        int32 _notchCount{ 0 };
    };
} // namespace sw
