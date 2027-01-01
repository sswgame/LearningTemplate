/**
 * @file ICharacterDebugSubsystem.h
 * @brief 캐릭터별 디버그 설정(무적)을 묻고 바꾸는 창구입니다. 구현은 GameFrameworkDev(`CharacterDebugSubsystem`)라 배포에는 없고, 없으면 조회가 nullptr 입니다.
 * @details 값은 카탈로그(`*.characters.xml`)에 두지 않고 dev 팩의 `*.characterdebug.xml` 에 둔다. `CharacterIdentityComponent` 가 시작할 때 걸고 에디터의 캐릭터 창이 바꾼다.
 *          구현 DLL 은 핫 리로드하므로 부르는 쪽은 찾은 포인터를 들지 않고 쓸 때마다 `GameInstanceSubsystem::findSubsystem<ICharacterDebugSubsystem>()` 로 묻는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

namespace sw
{
    class GameObject;

    /** @class ICharacterDebugSubsystem @brief 캐릭터 id 로 가리는 디버그 설정입니다. 게임 스레드에서 부릅니다. */
    class ICharacterDebugSubsystem : public GameInstanceSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 개발 스위치

        /** @brief 이제 시작한 몸 @p body 에 캐릭터 @p characterID 의 설정을 겁니다. */
        virtual void applyTo( GameObject& body, const hashed_string& characterID ) = 0;
        /** @brief 캐릭터 @p characterID 가 무적이면 true 입니다. */
        [[nodiscard]] virtual bool isInvulnerable( const hashed_string& characterID ) const = 0;
        /** @brief 게임 인스턴스가 사는 동안의 무적을 켜거나 끕니다. 활성 씬에 이미 선 몸에도 겁니다. 파일은 고치지 않습니다. */
        virtual void setInvulnerable( const hashed_string& characterID, bool bInvulnerable ) = 0;
    };
} // namespace sw
