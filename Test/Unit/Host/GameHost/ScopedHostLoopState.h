/**
 * @file ScopedHostLoopState.h
 * @brief 케이스가 세운 `GameHostLoop` 가 하네스의 엔진에 남기는 것(월드 멈춤 · 씬 저장 막기 · 맡긴 게임 상태)을 되돌리는 테스트 픽스처입니다.
 */
#pragma once
#include "Core/Container/vector.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Module/IModuleStateTable.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Host/GameHost/GameHostLoop.h"

namespace sw::test
{
    /**
     * @class ScopedHostLoopState
     * @brief 만들 때의 값을 기억하고 사라질 때 바뀐 것만 되돌립니다.
     * @details 루프보다 먼저 선언한다 — 루프의 소멸(내리기)이 끝난 뒤에 되돌린다.
     */
    class ScopedHostLoopState
    {
    public:
        ScopedHostLoopState()
            : _pScenes{ engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? engine::EngineScopeUtil::findSubsystem<SceneSubsystem>() : nullptr }
            , _pStateStore{ engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? engine::EngineScopeUtil::findSubsystem<IModuleStateTable>() : nullptr }
            , _bWasPlaying{ _pScenes != nullptr && _pScenes->isWorldPlaying() }
            , _bWasSaveBlocked{ _pScenes != nullptr && _pScenes->isSaveBlocked() }
        {
        }
        ~ScopedHostLoopState()
        {
            vector<uint8> listLeftover;
            if ( _pStateStore != nullptr )
                (void)_pStateStore->take( GameHostLoop::kGameStateKey, listLeftover ); // 남은 것이 없으면 치울 것도 없다
            if ( _pScenes == nullptr )
                return;
            if ( _bWasPlaying && _pScenes->isWorldPlaying() == false )
                _pScenes->setScenePlaying( true );
            if ( _bWasSaveBlocked == false )
                _pScenes->setSaveBlockReason( {} );
        }

        ScopedHostLoopState( const ScopedHostLoopState& )            = delete;
        ScopedHostLoopState& operator=( const ScopedHostLoopState& ) = delete;

        SceneSubsystem*    getScenes() const { return _pScenes; }
        IModuleStateTable* getStateStore() const { return _pStateStore; }

    private:
        SceneSubsystem*    _pScenes;
        IModuleStateTable* _pStateStore;
        const bool         _bWasPlaying;
        const bool         _bWasSaveBlocked;
    };
} // namespace sw::test
