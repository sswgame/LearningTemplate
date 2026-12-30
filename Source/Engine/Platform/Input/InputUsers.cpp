#include "pch.h"

#include "Engine/Platform/Input/InputUsers.h"

#include "Core/Log/Logger.h"

#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"

namespace sw
{
    InputUsers::InputUsers( InputSubsystem& input )
        : _input{ input }
        , _listMap{}
        , _listDevices{}
        , _listConnectedPad{}
        , _sharedLayers{ Delegate<void()>{} } // 맵마다의 구독이 값과 함께 풀린다
    {
    }

    InputUsers::~InputUsers() = default;

    void InputUsers::createPrimaryMap()
    {
        SW_ASSERT( _listMap.empty() );
        _listMap.push_back( make_unique<InputMap>() );
        getPrimaryMap().setInputSubsystem( &_input );
    }

    void InputUsers::clear()
    {
        _sharedLayers.clear();
        _listDevices.clear();
        _listMap.clear();
    }

    bool InputUsers::open( uint32 userCount )
    {
        // 묶음을 읽지 않은 맵을 베끼면 아무 키도 듣지 않는 사용자가 생긴다.
        const bool bCanOpen      = _listMap.empty() == false && getPrimaryMap().getDef().getSourceCount() > 0 && isOpen() == false;
        const bool bCountInRange = 2 <= userCount && userCount <= kMaxUsers;
        if ( bCanOpen == false || bCountInRange == false )
        {
            SW_LOG_ERROR_ID( "InputSubsystem.LocalUsersRefused", "Local users (%#) could not be opened - the count must be 2 to %#, the input map must be loaded and no local users may be open (open: %#)", userCount,
                             kMaxUsers, getCount() );
            return false;
        }
        for ( uint32 userIndex = 1; userIndex < userCount; ++userIndex )
        {
            unique_ptr<InputMap> pUserMap = make_unique<InputMap>();
            pUserMap->setInputSubsystem( &_input );
            pUserMap->setDef( getPrimaryMap().getDef() );            // 재배치 · 켠 레이어 · 기본 바인딩까지 베낀다. 스택(주 사용자 폰의 레이어)은 그 사람의 것이라 베끼지 않는다
            pUserMap->shareAccessibilitySettings( getPrimaryMap() ); // 베끼면 열린 동안 바꾼 설정이 주 사용자에게만 듣는다
            _sharedLayers.forEach( [&pUserMap]( SharedLayer& shared )
            {
                applySharedLayer( shared, *pUserMap );
            } );
            _listMap.push_back( std::move( pUserMap ) );
        }
        _listDevices.resize( userCount );
        _listDevices[0]._bKeyboardMouse = SW_TRUE;
        pairDevices();
        SW_LOG_INFO_ID( "InputSubsystem.LocalUsersOpened", "%# local users share this screen - user 0 uses the keyboard and mouse", userCount );
        return true;
    }

    void InputUsers::close()
    {
        if ( isOpen() == false )
            return;
        _listMap.resize( 1 );
        _listDevices.clear();
        getPrimaryMap().setUserDevices( nullopt );
    }

    void InputUsers::pairDevices()
    {
        if ( isOpen() == false )
            return;
        _listConnectedPad.clear();
        for ( uint32 padIndex = 0; padIndex < kMaxGamepadSlot; ++padIndex )
        {
            const GamepadDevice* const pPad = _input.getGamepad( padIndex );
            if ( pPad != nullptr && pPad->isConnected() )
                _listConnectedPad.push_back( padIndex );
        }
        InputUserDevices::pairDevices( _listDevices, _listConnectedPad );
        for ( size_t userIndex = 0; userIndex < _listMap.size(); ++userIndex )
        {
            _listMap[userIndex]->setUserDevices( _listDevices[userIndex] );
        }
    }

    Subscription InputUsers::pushSharedLayer( const hashed_string& layer, bool bBlockLower )
    {
        return addSharedLayer( SharedLayer{ layer, {}, true, bBlockLower } );
    }

    Subscription InputUsers::enableSharedLayer( const hashed_string& layer )
    {
        return addSharedLayer( SharedLayer{ layer, {}, false, false } );
    }

    Subscription InputUsers::addSharedLayer( SharedLayer shared )
    {
        for ( const unique_ptr<InputMap>& pMap : _listMap )
        {
            applySharedLayer( shared, *pMap );
        }
        return _sharedLayers.add( std::move( shared ) );
    }

    void InputUsers::applySharedLayer( SharedLayer& shared, InputMap& map )
    {
        shared._listMapLayer.push_back( shared._bStacked ? map.pushLayer( shared._layer, shared._bBlockLower ) : map.getMutableLayerStack().enable( shared._layer ) );
    }

    void InputUsers::updateMaps( float32 deltaSeconds )
    {
        // 액션 콜백이 로컬 멀티를 열고 닫을 수 있어 번호로 돈다.
        // NOLINTNEXTLINE(modernize-loop-convert): 도는 동안 목록 크기가 바뀔 수 있어 범위 for 의 반복자는 무효가 된다
        for ( size_t userIndex = 0; userIndex < _listMap.size(); ++userIndex )
        {
            _listMap[userIndex]->update( deltaSeconds );
        }
    }

    void InputUsers::hideFrameEdges()
    {
        for ( const unique_ptr<InputMap>& pMap : _listMap )
        {
            pMap->hideFrameEdges();
        }
    }

    void InputUsers::restoreFrameEdges()
    {
        for ( const unique_ptr<InputMap>& pMap : _listMap )
        {
            pMap->restoreFrameEdges();
        }
    }

    bool InputUsers::isConnected( uint32 userIndex ) const
    {
        if ( userIndex == 0 )
            return true;
        if ( userIndex >= _listDevices.size() || _listDevices[userIndex]._padIndex.has_value() == false )
            return false;
        const GamepadDevice* const pPad = _input.getGamepad( *_listDevices[userIndex]._padIndex );
        return pPad != nullptr && pPad->isConnected();
    }

    bool InputUsers::usesGamepad( uint32 userIndex, uint32 padIndex ) const
    {
        if ( isOpen() == false )
            return userIndex == 0;
        return userIndex < _listDevices.size() && _listDevices[userIndex]._padIndex == padIndex;
    }
} // namespace sw
