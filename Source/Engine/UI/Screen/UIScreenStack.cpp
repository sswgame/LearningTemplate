#include "pch.h"

#include "Engine/UI/Screen/UIScreenStack.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/UI/Screen/UIScreen.h"

namespace sw
{
    namespace
    {
        struct UIScreenStackInternal
        {
            /** @brief 그리기 순서의 앞뒤를 비교합니다. 레이어가 먼저이고, 같은 레이어면 쌓인 순서입니다. */
            static bool isDrawnBefore( const UIScreen& lhs, const UIScreen& rhs )
            {
                if ( lhs.getDesc()._layer != rhs.getDesc()._layer )
                    return static_cast<uint8>( lhs.getDesc()._layer ) < static_cast<uint8>( rhs.getDesc()._layer );
                return false; // 같은 레이어면 뒤에 올린 것이 위이므로, 끼워 넣을 위치는 같은 레이어의 끝이다
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    UIScreenStack::UIScreenStack()
        : _listScreen{}
        , _handleAllocator{}
        , _nextPushOrder{ 0 }
    {
    }

    UIScreenStack::~UIScreenStack() = default;

    uint32 UIScreenStack::insert( unique_ptr<UIScreen> screen )
    {
        screen->_pushOrder = _nextPushOrder++;
        // 같은 레이어의 끝(그 레이어에서 맨 위)에 끼운다.
        uint32 at = static_cast<uint32>( _listScreen.size() );
        while ( at > 0 && UIScreenStackInternal::isDrawnBefore( *screen, *_listScreen[at - 1] ) )
        {
            --at;
        }
        _listScreen.insert( _listScreen.begin() + at, std::move( screen ) );
        return at;
    }

    unique_ptr<UIScreen> UIScreenStack::removeAt( uint32 index )
    {
        unique_ptr<UIScreen> screen = std::move( _listScreen[index] );
        VectorUtil::removeAt( _listScreen, static_cast<size_t>( index ) );
        return screen;
    }

    UIScreen* UIScreenStack::find( UIScreenHandle handle ) const
    {
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( screen->getHandle() == handle )
                return screen.get();
        }
        return nullptr;
    }

    uint32 UIScreenStack::getInputBarrierIndex( const vector<unique_ptr<UIScreen>>& listScreen )
    {
        for ( uint32 index = static_cast<uint32>( listScreen.size() ); index > 0; --index )
        {
            const UIScreen& screen = *listScreen[index - 1];
            if ( screen.receivesInput() && screen.shouldBlockLowerInput() )
                return index - 1;
        }
        return 0;
    }
} // namespace sw
