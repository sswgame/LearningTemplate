/**
 * @file TamerComponent.h
 * @brief 길들이는 쪽의 플레이어 입력입니다. 폰의 의도 버튼으로 곁의 생물을 길들이고 · 먹이고 · 명령하고 · 보관하고, 보관함에서 다시 부릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// `TamerComponent` 의 행동과 그 버튼 이름을 든 칸을 한 목록에서 낸다. 행동을 더하면 여기 한 줄과 그 칸(`PROPERTY`), 실행 코드(`runPending`)다.
// 칸 선언까지 목록에서 내지 않는 까닭: 반사 칸은 C++ 를 글로 읽는 도구(`reflection_schema.py` — 데이터 이름 검사 · 개명)가 `PROPERTY(...)` 다음의 멤버 선언만 알아본다.
#define SW_TAMER_ACTION_LIST( X ) \
    X( Tame, _tameButton )        \
    X( Feed, _feedButton )        \
    X( Order, _orderButton )      \
    X( Store, _storeButton )      \
    X( Summon, _summonButton )

namespace sw
{
    class GameObjectManager;
    class TameableComponent;

    /**
     * @class TamerComponent
     * @brief 길들이는 쪽 폰 오브젝트에 붙습니다. PrePhysics 틱에서 폰의 의도만 읽고, 실행은 틱 뒤로 미룹니다(`MountInteractionComponent` 와 같은 꼴).
     * @details 대상은 클라이언트가 보내지 않습니다. 서버가 종의 `reach` 안에서 가장 가까운 것을 고르고(길들이기는 야생, 나머지는 자기 것), 판정도 서버가 합니다.
     *          접속한 클라이언트의 버튼은 의도로 서버의 폰에 닿으므로 RPC 가 없습니다. 보관 · 소환은 같은 오브젝트의 `TamingRosterComponent` 가 합니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Tamer", Tooltip = "Intent buttons to tame, feed, order, store and summon the nearest creature" )
    class SW_GAME_API TamerComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit TamerComponent( GameObject& owner );
        ~TamerComponent() override = default;

        /** @brief 버튼 이름의 인덱스를 찾습니다. */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

    private:
        /** @brief 이번에 눌린 것입니다(틱이 적고 틱 뒤 작업이 읽는다). */
        enum class Action : uint8
        {
#define SW_TAMER_ACTION_ENUMERATOR( id, buttonField ) id,
            SW_TAMER_ACTION_LIST( SW_TAMER_ACTION_ENUMERATOR )
#undef SW_TAMER_ACTION_ENUMERATOR
            Count,
        };

        /** @brief 틱 뒤에 눌린 것을 실행합니다. */
        void runPending( GameObjectManager& manager );
        /** @brief `reach` 안의 가장 가까운 생물입니다. @p bMine 이면 자기 것, 아니면 야생. 없으면 nullptr 입니다. */
        TameableComponent* findNearest( GameObjectManager& manager, bool bMine ) const;

    private:
        PROPERTY( Category = "Taming", DisplayName = "Tame Button" )
        hashed_string _tameButton{};
        PROPERTY( Category = "Taming", DisplayName = "Feed Button" )
        hashed_string _feedButton{};
        PROPERTY( Category = "Taming", DisplayName = "Order Button" )
        hashed_string _orderButton{};
        PROPERTY( Category = "Taming", DisplayName = "Store Button" )
        hashed_string _storeButton{};
        PROPERTY( Category = "Taming", DisplayName = "Summon Button" )
        hashed_string _summonButton{};

        PROPERTY( Transient )
        optional<int32> _arrButtonIndex[static_cast<uint32>( Action::Count )]{};
        PROPERTY( Transient )
        uint8 _pendingMask{ 0 };
    };
} // namespace sw
