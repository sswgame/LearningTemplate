/**
 * @file InputMapTestAccess.h
 * @brief 테스트가 `InputMap` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Platform/Input/Map/InputMap.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "InputMapTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct InputMapTestAccess @brief `InputMap` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InputMapTestAccess
    {
        static constexpr const utf8* kFindAction = "findAction";
        static constexpr const utf8* kIsActionHandleDown = "isActionHandleDown";

        static constexpr const utf8* kDefField = "_def";
        static constexpr const utf8* kGetDefaultBinding = "getDefaultBinding";

        static void getDebugActionStates( const InputMap& self, vector<DebugActionState>& outListState )
        {
            outListState.clear();
            outListState.reserve( test::ReflectedFieldRead::readReference<InputMap::MapDef>( self, kDefField )._mapAction.size() );
            for ( const hashed_string& actName : test::ReflectedFieldRead::readReference<InputMap::MapDef>( self, kDefField )._listActionName ) // 디버그 표가 프레임마다 같은 순서로 보이게 저장 순서로
            {
                const InputMap::ActionEntry* pEntry = test::ReflectedMethod<const InputMap::ActionEntry*( const hashed_string& )>::call( self, kFindAction, actName );
                if ( pEntry == nullptr )
                    continue;
                const InputMap::ActionEntry& entry = *pEntry;
                DebugActionState             state{};
                state._action      = actName;
                state._layer       = entry._listBinding.empty() ? hashed_string{} : entry._listBinding[0]._binding._layer;
                state._valueType   = entry._definition._valueType;
                state._phase       = entry._state._currentPhase;
                state._value       = entry._state._currentValue;
                state._heldSeconds = entry._state._heldSeconds;
                state._bTriggered  = entry._state._bTriggered == SW_TRUE;
                state._bDown       = entry._state._bDown == SW_TRUE;
                outListState.push_back( state );
            }
        }
        static const ActionBinding* getDefaultBinding( const InputMap& self, const hashed_string& action, uint32 bindIndex ) { return test::ReflectedMethod<const ActionBinding*( const hashed_string&, uint32 )>::call( self, kGetDefaultBinding, action, bindIndex ); }
        static bool                 isActionDown( const InputMap& self, ActionHandle handle ) { return test::ReflectedMethod<bool( ActionHandle )>::call( self, kIsActionHandleDown, handle ); }
    };
} // namespace sw
