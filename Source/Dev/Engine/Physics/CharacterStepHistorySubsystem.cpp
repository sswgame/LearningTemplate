#include "pch.h"

#include "Dev/Engine/Physics/CharacterStepHistorySubsystem.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"

namespace sw
{
    /** @brief 모든 캐릭터의 스텝 기록 스위치입니다(개발 명령 `movement.history`). 자동화 단계가 시작 값으로 되돌린다. */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_movementHistory, false, "캐릭터 이동 스텝을 기록한다 (개발 명령 movement.history 와 같다)" );

    CharacterStepHistorySubsystem::CharacterStepHistorySubsystem()
        : _mutex{}
        , _mapKeyToRing{}
        , _engineView{ *this }
    {
    }

    void CharacterStepHistorySubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        // 기록은 살아 있는 캐릭터만 읽는다(HUD 섹션 `movement`). 끝난 게임의 캐릭터 기록은 아무도 읽지 않으니 어느 경계에서든 비운다.
        (void)boundary;
        ScopedLock<mutex> lock{ _mutex };
        _mapKeyToRing.clear();
    }

    const utf8* CharacterStepHistorySubsystem::findGameInstanceState() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _mapKeyToRing.empty() ? nullptr : "character step history";
    }

    void CharacterStepHistorySubsystem::setEnabled( bool bEnabled )
    {
        gv_movementHistory = bEnabled;
    }

    bool CharacterStepHistorySubsystem::isEnabled() const
    {
        return gv_movementHistory;
    }

    CharacterStepHistorySubsystem::CharacterKey CharacterStepHistorySubsystem::makeKey( const CharacterControllerComponent& character )
    {
        const ComponentHandle handle = character.getHandle();
        return CharacterKey{ handle.objectID(), handle.componentID() };
    }

    void CharacterStepHistorySubsystem::record( const CharacterControllerComponent& character, const float3& stepVelocity, const PhysicsCharacterState3D& result )
    {
        const CharacterKey key = makeKey( character );
        ScopedLock<mutex>  lock{ _mutex };
        StepRing&          ring                  = _mapKeyToRing[key];
        ring._arrRecord[ring._count % kCapacity] = StepRecord{ stepVelocity, result };
        ++ring._count;
    }

    void CharacterStepHistorySubsystem::collect( const CharacterControllerComponent& character, vector<StepRecord>& outListRecord ) const
    {
        outListRecord.clear();
        const CharacterKey key = makeKey( character );
        ScopedLock<mutex>  lock{ _mutex };
        const auto         found = _mapKeyToRing.find( key );
        if ( found == _mapKeyToRing.end() )
            return;
        const StepRing& ring  = found->second;
        const uint32    count = ring._count < kCapacity ? ring._count : kCapacity;
        for ( uint32 index = ring._count - count; index < ring._count; ++index )
        {
            outListRecord.push_back( ring._arrRecord[index % kCapacity] );
        }
    }
} // namespace sw

namespace sw
{
    namespace
    {
        /** @brief `movement.history on|off` — 캐릭터 이동 디버거(HUD 섹션 `movement`)의 스텝 기록. */
        DevCommandResult runMovementHistory( const vector<string>& listArgument )
        {
            bool bEnabled = false;
            if ( StringUtil::tryParseBool( listArgument[0], bEnabled ) == false )
                return DevCommandFailure::invalidArguments();
            engine::getSubsystem<CharacterStepHistorySubsystem>().setEnabled( bEnabled );
            return DevCommandReply::ok( bEnabled ? "movement.history on" : "movement.history off" );
        }
    } // namespace

    SW_DEV_COMMAND( MovementHistory, "movement.history", "movement.history on|off",
                    "Record the last character controller steps (request, result) for the movement debugger (hud.print movement)", &runMovementHistory );
} // namespace sw

namespace sw
{
    // 기록은 개발 도구가 들고, 엔진 창구 칸(`ICharacterStepObserver` — 정의는 CharacterControllerComponent.cpp)에 엔진이 보는 면을 건다. 배포 구성은 이 줄이 없어 칸이 빈다.
    SW_ENGINE_SUBSYSTEM_SLOT( CharacterStepHistorySubsystem );
    SW_ENGINE_SUBSYSTEM( CharacterStepHistorySubsystem, Shared, []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        CharacterStepHistorySubsystem& history  = scope.emplaceSubsystem<CharacterStepHistorySubsystem>();
        const bool                     bExposed = scope.exposeMember<ICharacterStepObserver>( history, history.getEngineView() );
        SW_ASSERT( bExposed );
        (void)bExposed;
    } );
} // namespace sw
