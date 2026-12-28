/**
 * @file PreparedMatchGameModeComponent.h
 * @brief 출발 준비(장비 · 편성 고르기)를 거쳐 싸움 한 판을 여는 액션 디렉터의 베이스입니다(수렵 · 레이드 · 폐허 시련).
 * @details 준비 화면이냐 싸움이냐, 출발, 자동 플레이의 출발을 쥔다. 무엇을 고르는지와 싸움 규칙은 키트마다 달라 파생에 남는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class PreparedMatchGameModeComponent
     * @brief 준비 → 싸움 → 결과를 진행하는 판입니다. 판을 열면 준비 화면이고 `depart` 가 싸움을 엽니다.
     */
    REFLECT( Abstract, Category = "Action", DisplayName = "Prepared Match Game Mode", Tooltip = "Base of the game modes whose match opens with a preparation screen and departs into one fight" )
    class SW_KIT_BASE_API PreparedMatchGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        ~PreparedMatchGameModeComponent() override;

        /** @brief 준비한 것으로 싸움을 엽니다(`startEncounter`). 준비 중이 아니거나 열지 못하면 그대로입니다. */
        void depart();
        bool isPreparing() const { return isStarted() && _bPreparing == SW_TRUE; }
        /** @brief 출발한 판이면 true 입니다(끝난 판도 다시 열 때까지 그렇다). */
        bool isEncounterOpen() const { return isStarted() && _bPreparing == SW_FALSE; }
        bool isAcceptingInput() const override { return isAwaitingPlayerCommand(); }

        FUNCTION( Watch = "PreparedMatch.Preparing", Tooltip = "1 on the preparation screen, 0 after the match departed" )
        optional<int32> findPreparing() const;

    protected:
        explicit PreparedMatchGameModeComponent( GameObject& owner );

        /** @brief 준비 화면이면 자동 플레이의 출발만 보고, 출발한 뒤에는 `updateEncounter` 를 부릅니다. */
        void updateMatch( GameSeconds frameTime ) override;

        /** @brief 고른 것으로 싸움을 엽니다. 출발하지 못하면 까닭을 로그에 남기고 false 입니다. `depart` 만 부릅니다. */
        [[nodiscard]] virtual bool startEncounter() = 0;
        /** @brief 출발한 판의 걸음입니다(`updateMatch` 계약). */
        virtual void updateEncounter( GameSeconds frameTime ) = 0;
        /** @brief 자동 플레이가 지금 출발해도 되면 true 입니다. 준비 화면에 딴 놀이를 펴는 디렉터만 덮는다. */
        virtual bool canAutoDepart() const { return true; }

        /** @brief 호스트의 판을 따르는 디렉터가 받은 준비 여부로 맞춥니다. 스스로 도는 판은 `depart` 만 쓴다. */
        void setPreparing( bool bPreparing ) { _bPreparing = bPreparing ? SW_TRUE : SW_FALSE; }

    private:
        PROPERTY( RuntimeState )
        uint8                  _bPreparing : 1;
        [[maybe_unused]] uint8 _reserved   : 7;
    };
} // namespace sw
