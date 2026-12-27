/**
 * @file WesternInteractionComponent.h
 * @brief 세상에 놓인 서부극 행동 자리(금고 · 사슴 · 교역소 · 보안관 사무소)입니다. 범죄를 보는 사람은 장르 공용 `LawWitnessComponent` 입니다. 게임은 데이터로 놓고 버튼 하나로 가장 가까운 자리를 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternOutlaw.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ItemDef;
    struct WesternAnimalDef;
    struct WesternBusinessDef;
    struct LawCrimeDef;
    struct WesternHitZoneDef;
    struct WesternHonorActionDef;
    class GameObject;
    class GameObjectManager;
    class WesternCarcassComponent;
    class WesternStore;

    /**
     * @class WesternInteractionComponent
     * @brief 플레이어가 곁에서 할 수 있는 일 하나입니다. 무엇을 하는지는 데이터(`_kind` 와 그 종류의 칸 — 범죄 · 행동 · 사냥감 · 음식 · 옷)이고, 규칙은 `WesternOutlaw` 가 돌립니다. 언리얼 Smart Object 처럼 "세상 쪽에 놓인 행동" 의 자리입니다(기억에 의존한 비교).
     * @details `useNearest` 가 거리(`_reach`)로 고른다(`InteractionView` — 상호작용과 같은 계산). `_bOnce` 면 한 번 쓴 뒤 다시 고르지 않고, `_bHideWhenUsed` 면 오브젝트를 끈다(잡은 사슴).
     *          사용 횟수는 씬 상태에 실린다. 가리키는 항목은 종류마다 다른 카탈로그라 칸을 종류마다 둔다(`CatalogKey` — 한 칸이 종류에 따라 다른 표를 가리키면 쿠커 · 인스펙터가
     *          어느 표인지 모른다). 예전 한 칸 `_id` 는 지웠다.
     */
    REFLECT( Category = "Western", DisplayName = "Western Deed", Tooltip = "A spot where the player can do something: a crime, a hunt, a sale, a meal" )
    class SW_KIT_API WesternInteractionComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( WesternInteractionComponent );

        explicit WesternInteractionComponent( GameObject& owner )
            : Component{ owner }
            , _bOnce{ SW_FALSE }
            , _bHideWhenUsed{ SW_FALSE }
            , _bAlarm{ SW_FALSE }
        {
        }
        ~WesternInteractionComponent() override = default;

        /** @brief @p position 곁에서 쓸 수 있는 가장 가까운 자리를 @p outlaw 에게 행하게 합니다. 게임 스레드에서 부릅니다. 행했으면 그 자리이고, 없거나 거절되면 nullptr 입니다. */
        static WesternInteractionComponent* useNearest( GameObjectManager& manager, const float3& position, WesternOutlaw& outlaw, WesternStore* pStore, bool bSkipCargo );
        /** @brief 씬의 @p kind 자리 가운데 처음 것입니다. 없으면 nullptr 입니다. */
        static const WesternInteractionComponent* findFirst( const GameObjectManager& manager, WesternInteractionKind kind );
        WesternInteractionKind                    getKind() const { return _kind; }
        /**
         * @brief @p position 곁에서 쓸 수 있는 가장 가까운 사냥 자리를 데드아이로 표시합니다(표시 개수는 데드아이 단계가 정한다). 이미 표시한 자리는 건너뜁니다.
         *        표시한 자리이면 그 자리이고, 곁에 사냥 자리가 없거나 데드아이가 꺼졌거나 표시가 가득 찼으면 nullptr 입니다. 게임 스레드에서 부릅니다.
         */
        static WesternInteractionComponent* markNearest( GameObjectManager& manager, const float3& position, WesternSurvival& inoutSurvival );
        /** @brief @p listMark(오브젝트 id)의 자리를 표시한 차례로 행합니다. 행한 자리를 @p outListUsed 에 모읍니다(사냥감이 이미 쓰였거나 거절된 자리는 건너뛴다). 게임 스레드에서 부릅니다. */
        static void fireMarked( GameObjectManager& manager, const vector<uint64>& listMark, WesternOutlaw& outlaw, vector<const WesternInteractionComponent*>& outListUsed );

        /** @brief 씬의 @p kind 자리를 지금까지 쓴 횟수의 합입니다(사냥 수 — 데드아이 단계가 오르는 기준). 사용 횟수는 씬 상태에 실려 불러와도 그대로다. */
        static int32 countUses( const GameObjectManager& manager, WesternInteractionKind kind );

        bool canUse() const { return _bOnce == false || _useCount == _restoredCount; }
        /** @brief @p animal 을 잡는 사냥 자리면 true 입니다. */
        bool isHuntOf( const hashed_string& animal ) const { return _kind == WesternInteractionKind::Hunt && _animal.key() == animal; }
        /** @brief 이 사냥 자리의 사체가 눕는 몸(`_carcassBody` 의 `WesternCarcassComponent`)입니다. 가리키는 것이 없거나 그 컴포넌트가 없으면 nullptr 입니다(사체를 들어 옮기는 판을 열 때 디렉터가 본다). */
        const WesternCarcassComponent* findCarcassBody( const GameObjectManager& manager ) const;
        /** @brief 쓴 자리를 다시 쓸 수 있게 하고 오브젝트를 켭니다(돌아온 사냥감). 쓴 횟수(사냥 수)는 그대로입니다. 게임 스레드, 틱 밖에서 부릅니다. */
        void restore();
        /** @brief 포식자에게 잡힌 것으로 칩니다. 사냥 자리를 닫고 숨기되 사냥 수 · 전리품 · 명예에는 닿지 않습니다. `restore` 가 되돌립니다. 게임 스레드, 틱 밖에서 부릅니다. */
        void takeByPredator();
        /** @brief 이 자리를 쓰면 놀라는 말의 놀람 세기(0..1)입니다. 0 이면 말이 놀라지 않습니다. */
        float32 getFright() const { return _fright; }
        /** @brief 놀람이 닿는 거리(m)입니다. */
        float32 getFrightRange() const { return _frightRange; }

    private:
        /** @brief @p position 곁에서 쓸 수 있는 가장 가까운 자리입니다(`_reach` 안). @p bHuntOnly 면 사냥 자리만 보고 @p listSkipID(오브젝트 id)는 건너뜁니다. 없으면 nullptr 입니다. */
        static WesternInteractionComponent* findNearest( GameObjectManager& manager, const float3& position, bool bHuntOnly, bool bSkipCargo, const vector<uint64>& listSkipID );
        /** @brief 이 자리의 행동을 @p outlaw (가게 행동은 @p pStore — 없으면 거절)가 행하게 하고 썼음을 적습니다. 거절되면 false 이고 아무것도 쓰지 않습니다. */
        [[nodiscard]] bool perform( GameObjectManager& manager, WesternOutlaw& outlaw, WesternStore* pStore );
        /** @brief 오브젝트 자리에서 일어난 행동으로 만듭니다. */
        WesternInteraction makeInteraction( const float3& position ) const;
        /** @brief 종류가 가리키는 항목 id 입니다(그 종류의 칸). 항목이 없는 종류(가죽 벗기기 · 팔기 · 현상금 · 구금 · 계산 · 짐)는 빈 이름입니다. */
        hashed_string findKindID() const;
        /** @brief 썼음을 적고, 정한 대로 오브젝트를 끕니다. */
        void markUsed();

    private:
        PROPERTY( Category = "Deed", DisplayName = "Kind", Tooltip = "What the player does here" )
        WesternInteractionKind _kind{ WesternInteractionKind::HonorAction };
        PROPERTY( Category = "Deed", DisplayName = "Crime", Tooltip = "Crime: <Crime id> in the western catalog", EditCondition = "_kind == Crime", EditConditionHides )
        CatalogKey<LawCrimeDef> _crime{};
        PROPERTY( Category = "Deed", DisplayName = "Honor Action", Tooltip = "Honor action (HonorAction, and the price of SilenceWitness): <Honor><Action id> in the western catalog" )
        CatalogKey<WesternHonorActionDef> _honorAction{};
        PROPERTY( Category = "Hunt", DisplayName = "Animal", Tooltip = "Hunt: <Animal id> in the western catalog", EditCondition = "_kind == Hunt", EditConditionHides )
        CatalogKey<WesternAnimalDef> _animal{};
        PROPERTY( Category = "Deed", DisplayName = "Food", Tooltip = "Eat: <Item id> with a WesternFood fragment in the item catalog", EditCondition = "_kind == Eat", EditConditionHides )
        CatalogKey<ItemDef> _food{};
        PROPERTY( Category = "Deed", DisplayName = "Clothing", Tooltip = "Change clothes: <Item id> with a WesternClothing fragment in the item catalog", EditCondition = "_kind == ChangeClothes", EditConditionHides )
        CatalogKey<ItemDef> _clothing{};
        PROPERTY( Category = "Deed", DisplayName = "Goods", Tooltip = "Pick goods: <Item id> the store of the director stocks", EditCondition = "_kind == PickGoods", EditConditionHides )
        CatalogKey<ItemDef> _goods{};
        PROPERTY( Category = "Deed", DisplayName = "Business", Tooltip = "Buy property: <Business id> in the western catalog", EditCondition = "_kind == BuyProperty", EditConditionHides )
        CatalogKey<WesternBusinessDef> _business{};
        PROPERTY( Category = "Hunt", DisplayName = "Weapon", Tooltip = "Hunt: <Item id> of the killing shot (its WesternHuntWeapon fragment)" )
        CatalogKey<ItemDef> _weapon{};
        PROPERTY( Category = "Hunt", DisplayName = "Hit Zone", Tooltip = "Hunt: <HitZone id> of the killing shot" )
        CatalogKey<WesternHitZoneDef> _zone{};
        PROPERTY( Category = "Hunt", DisplayName = "Hit Count", Min = 1, Tooltip = "Hunt: shots that hit; more than one lowers the pelt" )
        int32 _hitCount{ 1 };
        PROPERTY( Category = "Hunt", DisplayName = "Carcass Body", Tooltip = "Hunt: object with a Western Carcass component that turns on where this animal stands when it is hunted; needed only when the western catalog hauls carcasses (<Haul>)" )
        GameObjectHandle _carcassBody{};
        PROPERTY( Category = "Deed", DisplayName = "Reach", Min = 0.1, Units = m )
        float32 _reach{ 2.5f };
        PROPERTY( Category = "Fright", DisplayName = "Fright", Min = 0, Max = 1, Tooltip = "How hard doing this deed frightens horses within the fright range (gunshots, crimes); 0 frightens none" )
        float32 _fright{ 0.0f };
        PROPERTY( Category = "Fright", DisplayName = "Fright Range", Min = 0, Units = m )
        float32 _frightRange{ 0.0f };
        PROPERTY( RuntimeState, Category = "Deed", DisplayName = "Use Count", Tooltip = "Runtime" )
        int32 _useCount{ 0 };
        PROPERTY( RuntimeState, Category = "Deed", DisplayName = "Restored Count", Tooltip = "Runtime: uses already given back by restore" )
        int32 _restoredCount{ 0 };
        PROPERTY( Category = "Deed", DisplayName = "Once", Tooltip = "Usable only the first time" )
        uint8 _bOnce : 1;
        PROPERTY( Category = "Deed", DisplayName = "Hide When Used", Tooltip = "Turn the object off after it is used (a hunted animal)" )
        uint8 _bHideWhenUsed : 1;
        PROPERTY( Category = "Deed", DisplayName = "Alarm", Tooltip = "A crime here rings an alarm: it is reported even with no witness" )
        uint8 _bAlarm : 1;
    };
} // namespace sw
