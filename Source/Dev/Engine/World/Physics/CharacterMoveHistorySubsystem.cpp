#include "pch.h"

#include "Dev/Engine/World/Physics/CharacterMoveHistorySubsystem.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    /** @brief 모든 캐릭터의 스텝 기록 스위치입니다(개발 명령 `movement.history`). 자동화 단계가 시작 값으로 되돌린다. */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_movementHistory, false, "캐릭터 이동 스텝을 기록한다 (개발 명령 movement.history 와 같다)" );

    CharacterMoveHistorySubsystem::CharacterMoveHistorySubsystem()
        : _mutex{}
        , _mapKeyToRing{}
        , _characterMoveListener{ *this }
    {
    }

    void CharacterMoveHistorySubsystem::resetGameInstanceState( GameInstanceBoundary /*boundary*/ )
    {
        // 기록은 살아 있는 캐릭터만 읽는다(HUD 섹션 `movement`). 끝난 게임의 캐릭터 기록은 아무도 읽지 않으니 어느 경계에서든 비운다.
        ScopedLock<mutex> lock{ _mutex };
        _mapKeyToRing.clear();
    }

    const utf8* CharacterMoveHistorySubsystem::findGameInstanceStateName() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _mapKeyToRing.empty() ? nullptr : "character step history";
    }

    void CharacterMoveHistorySubsystem::setEnabled( bool bEnabled )
    {
        gv_movementHistory = bEnabled;
    }

    bool CharacterMoveHistorySubsystem::isEnabled() const
    {
        return gv_movementHistory;
    }

    CharacterMoveHistorySubsystem::CharacterKey CharacterMoveHistorySubsystem::makeKey( const CharacterControllerComponent& character )
    {
        const ComponentHandle handle = character.getHandle();
        return CharacterKey{ handle.objectID(), handle.getComponentID() };
    }

    void CharacterMoveHistorySubsystem::record( const CharacterControllerComponent& character, const float3& stepVelocity, const PhysicsCharacterState3D& result )
    {
        const CharacterKey key = makeKey( character );
        ScopedLock<mutex>  lock{ _mutex };
        _mapKeyToRing[key].push( MoveRecord{ stepVelocity, result } );
    }

    void CharacterMoveHistorySubsystem::collect( const CharacterControllerComponent& character, vector<MoveRecord>& outListRecord ) const
    {
        outListRecord.clear();
        const CharacterKey key = makeKey( character );
        ScopedLock<mutex>  lock{ _mutex };
        const auto         found = _mapKeyToRing.find( key );
        if ( found == _mapKeyToRing.end() )
            return;
        for ( const MoveRecord& record : found->second )
        {
            outListRecord.push_back( record );
        }
    }

    void CharacterMoveHistorySubsystem::removeCharacter( const CharacterControllerComponent& character )
    {
        const CharacterKey key = makeKey( character );
        ScopedLock<mutex>  lock{ _mutex };
        _mapKeyToRing.erase( key );
    }

    namespace
    {
        /** @brief `movement.history on|off` — 캐릭터 이동 디버거(HUD 섹션 `movement`)의 스텝 기록. */
        DevCommandResult runMovementHistory( const vector<string>& listArgument )
        {
            bool bEnabled = false;
            if ( StringUtil::tryParseBool( listArgument[0], bEnabled ) == false )
                return DevCommandFailure::invalidArguments();
            engine::EngineScopeUtil::getSubsystem<CharacterMoveHistorySubsystem>().setEnabled( bEnabled );
            return DevCommandReply::ok( bEnabled ? "movement.history on" : "movement.history off" );
        }
    } // namespace

    SW_DEV_COMMAND( MovementHistory, "movement.history", "movement.history on|off",
                    "Record the last character controller steps (request, result) for the movement debugger (hud.print movement)", &runMovementHistory );

    // 기록은 개발 도구가 들고, 엔진 창구 칸(`ICharacterMoveListener` — 정의는 CharacterControllerComponent.cpp)에 엔진이 보는 면을 건다. 배포 구성은 이 줄이 없어 칸이 빈다.
    SW_ENGINE_SUBSYSTEM_SLOT( CharacterMoveHistorySubsystem );
    SW_ENGINE_SUBSYSTEM( CharacterMoveHistorySubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        CharacterMoveHistorySubsystem& history  = scope.emplaceSubsystem<CharacterMoveHistorySubsystem>();
        [[maybe_unused]] const bool    bExposed = scope.exposeMember<ICharacterMoveListener>( history, history.getCharacterMoveListener() );
        SW_ASSERT( bExposed );
    } );
} // namespace sw
