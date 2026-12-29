/**
 * @file GameAutoplaySubsystem.cpp
 * @brief 게임 자동 플레이의 개발 쪽 — 콘솔 `autoplay` 와 런타임 칸 `IGameAutoplayQuery` 를 채우는 서브시스템입니다.
 * @details 등록 틀(`SW_GAME_AUTOPLAY` · `GameAutoplayRegistration`)은 게임 `Dev/` 가 쓰므로 EngineDev(`Dev/Engine/System/Config/GameAutoplay.h`)에 있고, 켜는 장치만 개발 도구다(배포 구성은 짓지 않는다 —
 *          칸이 비어 게임 모드는 씬 데이터만 본다). 언리얼 치트 매니저(배포본에 없음)와 같은 갈림.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Dev/Engine/System/Config/GameAutoplay.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/IGameAutoplayQuery.h"

namespace sw
{
    namespace
    {
        struct GameAutoplaySubsystemInternal
        {
            static DevCommandResult runAutoplay( const vector<string>& listArgument )
            {
                const GameAutoplayRegistration* pActive = GameAutoplayRegistration::getEntries().findLast();
                if ( pActive == nullptr )
                    return DevCommandFailure::make( "this game has no autoplay (SW_GAME_AUTOPLAY)" );
                if ( listArgument.size() == 1 )
                {
                    bool bOn{ false };
                    if ( StringUtil::tryParseBool( listArgument[0], bOn ) == false )
                        return DevCommandFailure::invalidArguments();
                    pActive->setEnabled( bOn );
                }
                return DevCommandReply::okFormat( "%# autoplay %# (%#)", pActive->_pGameName, pActive->isEnabled() ? "on" : "off", pActive->_pVariableName );
            }
        };
    } // namespace

    SW_DEV_COMMAND( Autoplay, "autoplay", "autoplay [on|off]", "Show or switch the game's autoplay (AI drives the player - SW_GAME_AUTOPLAY)",
                    &GameAutoplaySubsystemInternal::runAutoplay );

    /** @brief 런타임 칸 `IGameAutoplayQuery` 의 구현입니다 — 등록된 개발 스위치를 읽습니다. */
    class GameAutoplayQuery final : public IGameAutoplayQuery
    {
    public:
        [[nodiscard]] bool isGameAutoplayOn() const override
        {
            const GameAutoplayRegistration* pActive = GameAutoplayRegistration::getEntries().findLast();
            return pActive != nullptr && pActive->isEnabled();
        }
    };

    /**
     * @class GameAutoplaySubsystem
     * @brief 개발 구성에서 런타임 칸 `IGameAutoplayQuery` 를 채우는 서브시스템입니다. 배포 구성은 이 파일을 짓지 않아 칸이 비고, 게임 모드는 씬 데이터만 본다.
     * @details 창구는 멤버로 들고 `exposeMember` 로 건다(다중 상속을 두지 않는다).
     */
    class GameAutoplaySubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "GameAutoplaySubsystem", MemoryTag::EngineMisc );
        SW_SUBSYSTEM_SLOT( GameAutoplaySubsystem, Optional, ScopeOnly );

        IGameAutoplayQuery& getQuery() { return _query; }

    private:
        GameAutoplayQuery _query;
    };

    SW_ENGINE_SUBSYSTEM( GameAutoplaySubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        GameAutoplaySubsystem&      subsystem = scope.emplaceSubsystem<GameAutoplaySubsystem>();
        [[maybe_unused]] const bool bExposed  = scope.exposeMember<IGameAutoplayQuery>( subsystem, subsystem.getQuery() );
        SW_ASSERT( bExposed );
    } );
} // namespace sw
