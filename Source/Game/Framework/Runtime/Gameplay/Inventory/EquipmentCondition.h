/**
 * @file EquipmentCondition.h
 * @brief 장착 조건입니다. 아이템을 끼려면 무엇이 있어야 하는지(세트 완성, 세트 n 조각, 다른 장비의 태그, 캐릭터 태그, 체형)와 조건이 깨질 때의 처리를 정합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct EquipmentSlot;
    struct EquipmentCharacterContext;

    class ItemCatalog;
    class IEquipmentSetLookup;

    /** @brief 장착 조건의 종류입니다. */
    enum class EquipmentConditionKind : uint8
    {
        SetComplete = 0, ///< 세트의 모든 조각을 끼고 있다
        SetPieces,       ///< 세트 조각을 `pieces` 개 이상 끼고 있다(`setPieces`)
        EquippedTag,     ///< 다른 슬롯의 장비 하나가 태그(하위 태그 포함)를 가지고 있다
        CharacterTag,    ///< 캐릭터가 태그(하위 태그 포함)를 가지고 있다
        BodyShape        ///< 캐릭터의 체형이 목록에 있는 것 중 하나다
    };

    /** @brief 장착 조건이 깨질 때(세트 한 조각을 벗거나 태그를 잃을 때)의 처리 방식입니다. 아이템마다 데이터로 고릅니다. */
    ENUM()
    enum class EquipBreakPolicy : uint8
    {
        UnequipTogether = 0, ///< 함께 벗는다(벗은 것은 호출한 쪽에 돌려준다)
        KeepHidden,          ///< 낀 채로 둔다. 외형에서 숨기고, 능력치와 다른 조건에서는 세지 않는다
        RefuseUnequip        ///< 조건을 깨뜨리는 벗기와 바꿔 끼기를 거부한다. 캐릭터 쪽 변화로 깨지면 숨김으로 둔다
    };

    /** @brief `setPieces(id, n)` 의 칸입니다. */
    REFLECT()
    struct SW_GAME_API EquipmentSetPiecesArgs
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _set{};
        PROPERTY( Required, Min = 1 )
        int32 _pieces{ 1 };
    };

    /**
     * @brief 장착 조건 하나입니다. 한 아이템의 조건은 모두 맞아야 합니다(AND).
     * @details 판정은 공통 조건 · 동작의 식(`_expr`)입니다. `<Requires set="x" pieces="2"/>` 는 `setPieces(x, 2)` 로 컴파일하는 줄임말이고, `tag` · `bodyShape` 는 외형 규칙과 같은 이름입니다.
     *          나머지 칸은 읽기 때의 정적 검사(조건 순환 · 없는 세트)가 읽습니다 — 식은 함수 포인터라 무엇을 묻는지 답하지 못합니다.
     */
    struct SW_GAME_API EquipmentCondition
    {
        ConditionExpr          _expr{};
        hashed_string          _uniqueID{}; ///< SetComplete, SetPieces 에서 쓴다
        TagID                  _tag{};      ///< EquippedTag 에서 쓴다
        EquipmentConditionKind _kind{ EquipmentConditionKind::SetComplete };

        /**
         * @brief 슬롯 @p selfSlotIndex 의 아이템 조건 @p condition 이 @p listSlot 에서 맞는지 판정합니다.
         * @details 다른 장비의 태그는 자기 슬롯과 숨김 슬롯을 빼고 검사한다. 세트 조건은 @p pSetLookup 이 없으면 맞지 않는다.
         */
        static bool isMet( const EquipmentCondition& condition, const vector<EquipmentSlot>& listSlot, int32 selfSlotIndex, const ItemCatalog& catalog,
                           const IEquipmentSetLookup* pSetLookup, const EquipmentCharacterContext& context );

        /**
         * @brief 아이템 조건끼리의 순환(A 가 B 를, B 가 A 를 요구)을 찾습니다. 순환이 있으면 그 경로를 @p outListCycle 에 담고 true 를 반환합니다.
         * @details 간선은 "A 의 조건을 B 가 채울 수 있다" 는 뜻이다. A 가 요구하는 세트의 조각이나 A 가 요구하는 태그를 가진 아이템이 B 가 된다.
         *          조건이 없는 아이템은 경로를 연결하지 않는다. 그냥 끼면 되기 때문이다. 자기 자신으로 가는 간선은 세지 않는다. 조건은 자기를 낀 상태로 판정하기 때문이다.
         */
        [[nodiscard]] static bool findConditionCycle( const ItemCatalog& catalog, const IEquipmentSetLookup* pSetLookup, vector<hashed_string>& outListCycle );
    };
} // namespace sw

namespace sw
{
    /** @brief 장착 조건이 참조하는 캐릭터 쪽 정보입니다. 캐릭터(장비의 주인)가 들고 장비가 빌려 봅니다. 바꾸면 `Equipment::settleCharacterChange` 를 부릅니다. */
    struct EquipmentCharacterContext
    {
        TagContainer  _tags{};
        hashed_string _bodyShape{}; ///< 체형 id(`BodyShape` 조건)
        hashed_string _bodyType{};  ///< 몸 종류(성별, 종족). 세트의 몸 변형을 고르는 데 쓴다
    };
} // namespace sw

namespace sw
{
    /** @brief 세트 조각을 몇 개 끼고 있는지 나타냅니다. */
    struct EquipmentSetProgress
    {
        int32 _equippedCount{ 0 };
        int32 _totalCount{ 0 };

        bool isComplete() const { return _totalCount > 0 && _equippedCount >= _totalCount; }
    };
} // namespace sw

namespace sw
{
    /** @brief 낀 장비가 주는 지속 이펙트 하나입니다. 같은 이펙트를 두 곳에서 받으면 둘 다 걸린다. */
    struct EquipmentWornEffect
    {
        hashed_string _effectID{};
        hashed_string _source{}; ///< 어디서 왔는지 — 슬롯("Head"), 끼운 칸("MainHand/0"), 세트("set:Knight/2")

        bool operator==( const EquipmentWornEffect& other ) const { return _effectID == other._effectID && _source == other._source; }
    };
} // namespace sw

namespace sw
{
    /**
     * @class IEquipmentSetLookup
     * @brief 장비 세트의 조각 정보를 `Equipment` 에 넘기는 인터페이스입니다. 세트 데이터는 외형 쪽(`EquipmentSetCatalog`)에 있고, 장착 규칙은 그 데이터를 참조만 합니다.
     */
    class IEquipmentSetLookup
    {
    public:
        IEquipmentSetLookup()                                            = default;
        virtual ~IEquipmentSetLookup()                                   = default;
        IEquipmentSetLookup( const IEquipmentSetLookup& )                = default;
        IEquipmentSetLookup& operator=( const IEquipmentSetLookup& )     = default;
        IEquipmentSetLookup( IEquipmentSetLookup&& ) noexcept            = default;
        IEquipmentSetLookup& operator=( IEquipmentSetLookup&& ) noexcept = default;

        virtual bool hasSet( const hashed_string& setID ) const = 0;
        /** @brief 슬롯 목록에서 세트 조각을 셉니다. 숨김(`_bSuppressed`) 슬롯은 세지 않습니다. */
        virtual EquipmentSetProgress computeProgress( const hashed_string& setID, const vector<EquipmentSlot>& listSlot, const hashed_string& bodyType ) const = 0;
        /** @brief 세트의 조각이 될 수 있는 모든 아이템(모든 몸 변형)을 추가합니다. 조건 순환 검사가 씁니다. */
        virtual void collectSetItems( const hashed_string& setID, vector<hashed_string>& outListItemID ) const = 0;
        /** @brief 두 아이템을 함께 낄 수 없는 조합(`<Exclusive>`)인지입니다. */
        virtual bool isExclusive( const hashed_string& itemA, const hashed_string& itemB ) const = 0;
        /** @brief 낀 조각 수가 채운 세트 효과(`<Bonus>`)를 모두 추가합니다. 숨김 슬롯은 세지 않습니다. */
        virtual void collectBonusEffects( const vector<EquipmentSlot>& listSlot, const hashed_string& bodyType, vector<EquipmentWornEffect>& outListEffect ) const = 0;
    };
} // namespace sw
