/**
 * @file StateRestoreValidator.cpp
 * @brief 복원 검사(`IStateRestoreValidator`)입니다. 다시 세우기나 시작이 읽은 상태를 바꿨으면 오류를 남깁니다. 어긋나면 키 복원 · 리플레이가 첫 틱에서 갈립니다.
 */
#include "pch.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/EngineDevTable.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Serialization/IStateRestoreValidator.h"

namespace sw
{
    namespace
    {
        /**
         * @class StateRestoreValidator
         * @brief 다시 세우기 앞의 바이트를 컴포넌트마다 들고 있다가 끝에서 견줍니다. 다시 세우기가 다른 컴포넌트의 복원을 부르면 둘이 함께 들린다.
         */
        class StateRestoreValidator final : public IStateRestoreValidator
        {
        public:
            void onRestoreNotifyStarted( const Component& component, vector<uint8> stateBytes ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                _mapRunningNotify[&component] = std::move( stateBytes );
            }

            void onRestoreNotifyFinished( const Component& component, const vector<uint8>& stateBytes ) override
            {
                vector<uint8> before;
                {
                    scoped_lock<mutex> lock{ _mutex };
                    const auto         found = _mapRunningNotify.find( &component );
                    if ( found == _mapRunningNotify.end() )
                        return;
                    before = std::move( found->second );
                    _mapRunningNotify.erase( found );
                }
                if ( before == stateBytes )
                    return;
                SW_LOG_ERROR_ID( "GameMode.StateRestoreOverwroteState", "GameMode '%#': onStateRestored changed carried state - carry the field in serializeGameState instead of resetting it there",
                                 component.getTypeName().c_str() );
            }

            void onDerivedStateRestored( const GameObject& object, const vector<uint8>& savedBytes ) override
            {
                // 다시 입혀도 다르면 코덱이 쓴 바이트를 읽지 못한다(앞의 SavedStateUnreadable 경고). 키 복원 · 리플레이가 첫 틱에서 갈린다.
                vector<uint8> bytesAfter;
                const bool    bCaptured = ComponentStateCodec::captureObject( object, bytesAfter );
                if ( bCaptured == false || bytesAfter == savedBytes )
                    return;
                SW_LOG_ERROR_ID( "GameObjectManager.DerivedStateOverwritten",
                                 "Derived object '%#': its restored component state does not come back after its start (onBeginPlay) in %# - the state codec does not read the bytes it wrote (see the warning above)",
                                 object.getName().c_str(), ComponentStateCodec::describeChangedEntries( savedBytes, bytesAfter ).c_str() );
            }

        private:
            mutex                                                            _mutex{};
            unordered_map<const Component*, vector<uint8>> _mapRunningNotify SW_GUARDED_BY( _mutex ){};
        };

#if defined( SW_DO_CHECKS )
        StateRestoreValidator                                                     s_stateRestoreValidator{};
        const EngineDevRegistration<&EngineDevTable::_stateRestore>::AutoRegister s_stateRestoreValidatorAutoRegister{ &s_stateRestoreValidator };
#endif
    } // namespace
} // namespace sw
