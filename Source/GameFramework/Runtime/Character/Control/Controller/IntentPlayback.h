/**
 * @file IntentPlayback.h
 * @brief 의도 기록(`ControlIntentHistory`, `.swreplay`)을 씬의 폰들에게 한 번에 재생하는 엔진 쪽 진입점입니다.
 * @details 기록의 트랙마다 같은 이름의 폰을 찾아 기록 조종자(`IntentTrackControllerComponent`)를 생성하고 `play` 합니다. 재생 UI, 카메라, 되감기와
 *          기록을 켜고 파일로 쓰는 명령줄과 에디터 버튼은 이 진입점을 부르는 쪽(게임, 에디터)이 맡습니다. 재생은 기록과 같은 씬을 처음부터 같은 고정 프레임 시간으로
 *          돌릴 때만 같은 궤적입니다(`ControlIntentHistory`).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    class ControlIntentHistory;
    class GameObjectManager;
    class IntentTrackControllerComponent;

    /**
     * @struct IntentPlayback
     * @brief 기록 재생을 시작하는 함수 모음입니다. 상태가 없습니다.
     */
    struct SW_GF_API IntentPlayback
    {
        /** @brief 폰마다 생성하는 기록 조종자 오브젝트 이름의 접두사입니다(뒤에 폰 이름). */
        static constexpr string_view kControllerPrefix = "IntentTrack.";

        /**
         * @brief 폰 @p pawnName 의 기록 조종자를 반환합니다. 없으면 오브젝트(`kControllerPrefix` + 폰 이름)와 컴포넌트를 만듭니다 — 기록 재생과 시나리오 `<Intent>` 가 같은 조종자를 씁니다.
         * @return 오브젝트나 컴포넌트를 만들지 못하면 nullptr 입니다. 게임 스레드의 틱 밖에서 부릅니다(오브젝트를 만든다).
         */
        static IntentTrackControllerComponent* getOrCreateTrackController( GameObjectManager& manager, string_view pawnName );

        /**
         * @brief @p history 의 트랙마다 같은 이름의 폰에 기록 조종자를 생성하고 다음 틱부터 재생합니다.
         * @param bReturnWhenDone 참이면 트랙이 끝난 뒤 폰을 원래 조종자에게 돌려줍니다. 거짓이면 멈춘 채 빙의를 유지합니다.
         * @param firstTick 기록의 이 틱(조종 틱 번호)부터 냅니다. 트랙의 첫 틱 이하면 처음부터입니다. 되감기가 키 틱에서 이어 돌 때 씁니다. 트랙이 그 틱 전에 끝났으면 건드리지 않습니다.
         * @param pOutSkippedCount 씬에 폰이 없거나 트랙에 빈 틱이 있어 재생하지 못한 트랙 수를 받습니다(nullptr 이면 안 받음).
         * @return 재생을 시작한 트랙 수입니다.
         */
        static uint32 start( GameObjectManager& manager, const ControlIntentHistory& history, bool bReturnWhenDone, uint32 firstTick, uint32* pOutSkippedCount = nullptr );

        /**
         * @brief 재생 세계가 키 틱 @p tick 으로 되돌린 뒤 부릅니다. 그 틱에 걸친 트랙(첫 틱이 @p tick 이하)만 그 자리부터 겁니다. 빙의는 트랙이 끝나도 유지합니다.
         * @details 첫 틱이 @p tick 보다 뒤인 트랙은 키에 없던 폰(키 뒤에 감독이 세운 적)의 것이다. 지금 같은 이름의 폰에 걸면 기록보다 앞서 몰고, 폰이 없으면 거짓 건너뜀이 된다.
         *          그런 트랙은 세계가 틱마다 `startTracksBeginningAt` 으로 그 첫 틱 앞에서 건다.
         *          자동 빙의가 AI 인 폰(감독이 세운 적)에는 트랙을 걸지 않는다. 폰이 실은 AI 조종자 상태가 해시에 들어 자동 빙의가 다시 세운 AI 가 판단을 이어야 한다.
         *          결정적 락스텝 리플레이(RTS 류)가 플레이어 입력만 틀고 AI 는 다시 돌리는 것과 같다(언리얼 데모 재생은 상태를 틀어 이 문제가 없다). 이 규칙은 아래 `startTracksBeginningAt` 도 같다.
         * @param pOutSkippedCount `start` 와 같다
         * @return 재생을 시작한 트랙 수입니다.
         */
        static uint32 resumeAt( GameObjectManager& manager, const ControlIntentHistory& history, uint32 tick, uint32* pOutSkippedCount = nullptr );
        /**
         * @brief 첫 틱이 @p tick 인 트랙만 같은 이름의 폰에 처음부터 겁니다(자동 빙의가 AI 인 폰은 빼고 — `resumeAt`). 재생 세계가 틱 @p tick 을 돌기 바로 전에 부릅니다.
         * @details 기록에서 그 폰이 처음 의도를 낸 틱이라, 한 틱 앞의 틱 뒤 처리(감독의 스폰 플러시)에서 선 폰이 지금 씬에 있다. 없으면 건너뛴 것으로 세고 경고한다.
         * @param pOutSkippedCount `start` 와 같다
         * @return 재생을 시작한 트랙 수입니다.
         */
        static uint32 startTracksBeginningAt( GameObjectManager& manager, const ControlIntentHistory& history, uint32 tick, uint32* pOutSkippedCount = nullptr );
    };
} // namespace sw
