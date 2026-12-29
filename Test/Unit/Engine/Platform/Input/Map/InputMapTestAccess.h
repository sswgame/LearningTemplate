/**
 * @file InputMapTestAccess.h
 * @brief 테스트가 `InputMap` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Platform/Input/Map/InputMap.h"

#if defined( SW_SHIPPING )
    #error "InputMapTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct InputMapTestAccess @brief `InputMap` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InputMapTestAccess
    {
        static void getDebugActionStates( const InputMap& self, vector<DebugActionState>& outStates )
        {
            outStates.clear();
            outStates.reserve( self._def._actionMap.size() );
            for ( const hashed_string& actName : self._def._actionNames ) // 디버그 표가 프레임마다 같은 순서로 보이게 저장 순서로
            {
                const InputMap::ActionEntry* pEntry = self.findAction( actName );
                if ( pEntry == nullptr )
                    continue;
                const InputMap::ActionEntry& entry = *pEntry;
                DebugActionState             state{};
                state._action      = actName;
                state._layer       = entry._bindings.empty() ? hashed_string{} : entry._bindings[0]._binding._layer;
                state._valueType   = entry._definition._valueType;
                state._phase       = entry._state._currentPhase;
                state._value       = entry._state._currentValue;
                state._heldSeconds = entry._state._heldSeconds;
                state._bTriggered  = entry._state._bTriggered == SW_TRUE;
                state._bDown       = entry._state._bDown == SW_TRUE;
                outStates.push_back( state );
            }
        }
        static const ActionBinding* getDefaultBinding( const InputMap& self, const hashed_string& action, uint32 bindIndex ) { return self.getDefaultBinding( action, bindIndex ); }
        static bool                 isActionDown( const InputMap& self, ActionHandle handle ) { return self.isActionDown( handle ); }
    };
} // namespace sw
