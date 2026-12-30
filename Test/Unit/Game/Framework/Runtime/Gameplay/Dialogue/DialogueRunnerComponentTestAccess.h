/**
 * @file DialogueRunnerComponentTestAccess.h
 * @brief 테스트가 `DialogueRunnerComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "DialogueRunnerComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct DialogueRunnerComponentTestAccess @brief `DialogueRunnerComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DialogueRunnerComponentTestAccess
    {
        static constexpr const utf8* kUpdate = "update";

        static void update( DialogueRunnerComponent& self, GameSeconds deltaTime ) { test::ReflectedMethod<void( GameSeconds )>::call( self, kUpdate, deltaTime ); }
        static optional<int32> findEvidenceRevision( const DialogueRunnerComponent& self, const hashed_string& evidenceID ) { return self.getRecord().getEvidence().findRevision( evidenceID ); }
    };
} // namespace sw
