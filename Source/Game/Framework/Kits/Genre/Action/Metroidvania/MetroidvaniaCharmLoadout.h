/**
 * @file MetroidvaniaCharmLoadout.h
 * @brief 부적(문양) 장착을 다룹니다. 가진 부적, 슬롯(노치) 비용, 넘겨 끼기(빈 슬롯이 하나라도 있으면 한 번 가능하며 대신 받는 피해 배율이 붙음), 낀 부적 능력치의 합을 관리합니다.
 * @details 할로우 나이트의 부적, 블라스퍼머스의 묵주 구슬, 더 라스트 페이스의 문양이 같은 규칙이다. 부적은 `MetroidvaniaCharm` 조각이 붙은 공통 아이템이고,
 *          능력치는 그 아이템의 기반 `StatBlock` 이라 이름은 게임이 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MetroidvaniaCharmFragment;

    class Archive;
    class ItemCatalog;
    class MetroidvaniaCatalog;
    class StatBlock;

    /** @brief 끼기와 벗기의 결과입니다. */
    ENUM()
    enum class MetroidvaniaCharmResult : uint8
    {
        Equipped = 0,
        Overcharmed, ///< 슬롯을 넘겨 꼈다(받는 피해 배율이 붙는다)
        Unequipped,
        UnknownCharm,
        NotOwned,
        AlreadyEquipped,
        NotEquipped,
        NotEnoughNotches,
    };

    /**
     * @class MetroidvaniaCharmLoadout
     * @brief 캐릭터 하나의 부적입니다. 넘겨 끼기는 규칙 `_bAllowOvercharm` 이 켜져 있고, 끼기 전에 쓴 슬롯이 전체보다 적을 때만 됩니다.
     * @details `Abstract`: 카탈로그를 빌려야 서므로 리플렉션이 만들지 않는다(`$ctor` 를 내지 않는다).
     */
    REFLECT( Abstract )
    class SW_KIT_API MetroidvaniaCharmLoadout
    {
    public:
        REFLECT_BODY();

        /**
         * @brief 카탈로그 규칙의 처음 슬롯 수로 만듭니다(가진 것과 낀 것은 비어 있습니다). 두 카탈로그는 빌려 쓴다.
         * @return 줍는 것(`<Pickup charm>`)이 가리키는 부적이 모두 @p items 에 `MetroidvaniaCharm` 조각과 함께 있으면 부적 상태입니다. 아니면 오류를 남기고 빈 값이다(판을 열지 않는다).
         * @details 기본 생성자가 없고 만들기가 실패할 수 있어서 `make` 로만 만든다: 카탈로그 없는 부적 상태가 형식으로 없으므로 메서드가 널을 검사하지 않는다(상태 읽기가 복사 · 이동 대입을 하므로 참조가 아닌 포인터로 든다).
         */
        [[nodiscard]] static optional<MetroidvaniaCharmLoadout> make( const MetroidvaniaCatalog& catalog, const ItemCatalog& items );

        /** @brief 부적을 얻습니다. 새로 얻었으면 true 를 반환합니다. */
        bool grantCharm( const hashed_string& charmID );
        /** @brief 슬롯을 늘립니다(슬롯 조각). */
        void addNotches( int32 count ) { _notchCount += count > 0 ? count : 0; }

        MetroidvaniaCharmResult equip( const hashed_string& charmID );
        /** @brief 낀 것이면 벗고 아니면 낍니다(넘겨 끼기 규칙은 `equip` 과 같다). */
        MetroidvaniaCharmResult toggle( const hashed_string& charmID ) { return isEquipped( charmID ) ? unequip( charmID ) : equip( charmID ); }
        /** @brief 가진 부적(얻은 순서)입니다. */
        const vector<hashed_string>& getOwned() const { return _ownedList; }

        /** @brief 낀 부적 능력치를 @p outStats 에 더합니다(먼저 비우지 않습니다). */
        void mergeStats( StatBlock& outStats ) const;
        /** @brief 넘겨 끼었으면 규칙의 배율을, 아니면 1을 반환합니다. */
        float32 computeDamageTakenScale() const;
        /** @brief 함께 낀 조합(`<Synergy>`)의 주는 피해 배율 곱입니다. 조합이 없으면 1 입니다. */
        float32 computeSynergyDamageScale() const;
        /** @brief 낀 부적 가운데 나침반(`compass`)이 있으면 true 입니다. */
        bool hasCompass() const;

        int32                        getNotchCount() const { return _notchCount; }
        const vector<hashed_string>& getEquipped() const { return _equippedList; }

        /**
         * @brief 가진 부적, 낀 부적(낀 순서), 슬롯 수를 씁니다. 카탈로그는 만들 때 받은 것이라 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 카탈로그에 없는 부적이거나 가지지 않은 부적을 끼었거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        friend struct MetroidvaniaCharmLoadoutTestAccess; ///< 테스트만 비공개 멤버를 본다

        MetroidvaniaCharmLoadout( const MetroidvaniaCatalog& catalog, const ItemCatalog& items );

        /** @brief 부적 조각입니다. 그 아이템에 조각이 없으면 nullptr 입니다. */
        const MetroidvaniaCharmFragment* findCharm( const hashed_string& charmID ) const;
        MetroidvaniaCharmResult          unequip( const hashed_string& charmID );
        int32                            computeUsedNotches() const;
        bool                             isOvercharmed() const { return computeUsedNotches() > _notchCount; }
        bool                             isOwned( const hashed_string& charmID ) const;
        bool                             isEquipped( const hashed_string& charmID ) const;

    private:
        const MetroidvaniaCatalog* _pCatalog;
        const ItemCatalog*         _pItemCatalog;
        PROPERTY( RuntimeState )
        vector<hashed_string> _ownedList{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _equippedList{}; ///< 낀 순서
        PROPERTY( RuntimeState, Min = 0 )
        int32 _notchCount{ 0 };
    };
} // namespace sw
