/**
 * @file ClueSenseComponent.h
 * @brief 누르고 있는 동안 둘레의 상호작용 대상을 외곽선으로 드러내는 단서 감각입니다(The Last of Us 의 Listen Mode, Red Dead Redemption 2 의 Eagle Eye).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class InteractableComponent;

    /**
     * @class ClueSenseComponent
     * @brief 폰의 버튼(`_senseButton`)을 누른 순간 반경 `_radius` 안에 있던 `InteractableComponent` 를 놓을 때까지 강조합니다.
     * @details 강조 방식 · 색은 상호작용 정의가 정한다. 강조 원천(`InteractionHighlightSource::Sense`)이 따로라 고른 대상(`Focus`)의 요청과 서로 지우지 않는다.
     *          듣기 모드(`ListenSense`)는 소리를 내는 대상만 드러내고, 이것은 가만히 있는 단서를 드러낸다(RDR2 Eagle Eye).
     */
    REFLECT( Category = "Interaction", DisplayName = "Clue Sense", Tooltip = "Highlights nearby interactables while the sense button is held" )
    class SW_GAME_API ClueSenseComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit ClueSenseComponent( GameObject& owner );
        ~ClueSenseComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 감각을 켜거나 끕니다(게임 스레드, 틱 밖). 켤 때 반경 안의 대상을 한 번 잡고, 끌 때 잡은 것을 놓습니다. */
        void setSenseActive( GameObjectManager& manager, bool bActive );

        FUNCTION( Watch = "Sense.Marked", Tooltip = "Interactables highlighted by the clue sense" )
        int32 getMarkedCount() const { return static_cast<int32>( _listMarked.size() ); }

    private:
        PROPERTY( Transient )
        vector<TComponentHandle<InteractableComponent>> _listMarked;
        PROPERTY( Transient )
        optional<int32> _senseIndex;
        PROPERTY( Category = "Sense", DisplayName = "Sense Button", Tooltip = "Pawn button held to sense" )
        hashed_string _senseButton{};
        PROPERTY( Category = "Sense", DisplayName = "Radius", Min = 0.0, Units = m )
        float32 _radius{ 12.0f };
        PROPERTY( Transient )
        uint8 _bHeld{ SW_FALSE }; ///< 버튼 상태(틱이 적는다)
        PROPERTY( Transient )
        uint8 _bApplied{ SW_FALSE }; ///< 지금 강조에 반영된 상태
    };
} // namespace sw
