/**
 * @file RHISwapChainManager.h
 * @brief 메인 창 밖의 창 스왑체인 묶음입니다 — 가진 창 · 이번 프레임에 그린 창 · 다음 프레임에 다시 만들 창을 한 곳에서 지킵니다.
 * @details 다섯 백엔드가 같은 목록 둘(가진 창 + 이 프레임 창)을 따로 들었다. 창을 부술 때 가진 목록에서만 빼면 이 프레임 목록에 매달린 포인터가 남는다 —
 *          `remove` 가 세 목록에서 함께 뺀다. 표시 · 신호 · 다시 만들기 같은 네이티브 일은 백엔드 몫이다.
 *          언리얼 `FRHIViewport` 목록과 Godot `DisplayServer` 창마다 스왑체인을 렌더 장치가 들고 프레임마다 표시할 창을 모으는 것과 같은 자리다(기억에 의존한 비교).
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/IRHISwapChain.h"

namespace sw
{
    /**
     * @class RHISwapChainManager
     * @brief 백엔드 창 스왑체인(`TSwapChain`) 묶음입니다. 렌더 스레드(와 렌더 스레드를 세운 뒤의 파괴)가 쓴다.
     * @details 가진 창에 더하기(`add`)만 렌더 스레드가 도는 동안 게임 스레드가 부른다 — 새 창을 띄우며 렌더 스레드를 비우지 않게 그 목록만 잠근다. 이 프레임 · 다시 만들기 목록은
     *          낸 스냅샷이 아는 창만 들어가므로 더하기가 건드리지 않는다. 빼기는 렌더 스레드를 비운 뒤라 `collectOwned` 가 낸 포인터는 렌더 스레드가 쓰는 동안 살아 있다.
     */
    template <typename TSwapChain>
    class RHISwapChainManager
    {
    public:
        // ------------------------------------------------------------------------------
        // 1) 가진 창
        // ------------------------------------------------------------------------------
        /** @brief 같은 백엔드가 지은 창 하나를 넘겨받고 그 포인터를 돌려줍니다. 렌더 스레드가 도는 동안 불러도 됩니다. */
        IRHISwapChain* add( unique_ptr<IRHISwapChain> pSwapChain )
        {
            scoped_lock<mutex> lock{ _ownedMutex };
            _listOwned.push_back( unique_ptr<TSwapChain>{ static_cast<TSwapChain*>( pSwapChain.release() ) } );
            return _listOwned.back().get();
        }
        /** @brief 창을 세 목록 모두에서 빼고 놓습니다(이 프레임 · 다시 만들기 목록에 매달리지 않는다). */
        void remove( const TSwapChain& swapChain )
        {
            const auto isThis = [&swapChain]( const TSwapChain* pEntry )
            { return pEntry == &swapChain; };
            (void)VectorUtil::removeIf( _listFrame, isThis );
            (void)VectorUtil::removeIf( _listRebuild, isThis );
            scoped_lock<mutex> lock{ _ownedMutex };
            (void)VectorUtil::removeIf( _listOwned, [&swapChain]( const unique_ptr<TSwapChain>& pEntry )
            { return pEntry.get() == &swapChain; } );
        }
        /**
         * @brief 가진 창의 목록 사본입니다. 창마다 네이티브 호출(창 메시지를 보낼 수 있다)을 하므로 잠금을 쥔 채 돌지 않게 사본을 냅니다.
         * @details 프레임마다 부르는 백엔드가 있어 사본은 용량을 남기는 멤버다. 다음 `collectOwned` · `clear` 전까지 쓴다.
         */
        const vector<TSwapChain*>& collectOwned()
        {
            _listCollected.clear();
            scoped_lock<mutex> lock{ _ownedMutex };
            for ( const unique_ptr<TSwapChain>& pEntry : _listOwned )
            {
                _listCollected.push_back( pEntry.get() );
            }
            return _listCollected;
        }
        /** @brief 모든 창을 놓습니다(네이티브 객체는 부르는 쪽이 먼저 부쉈다). */
        void clear()
        {
            _listCollected.clear();
            _listFrame.clear();
            _listRebuild.clear();
            scoped_lock<mutex> lock{ _ownedMutex };
            _listOwned.clear();
        }

        // ------------------------------------------------------------------------------
        // 2) 이번 프레임에 그린 창 — endFrame 이 신호 · 표시한 뒤 비운다
        // ------------------------------------------------------------------------------
        /** @brief 이번 프레임에 이 창을 그린다고 적습니다. 처음 적었으면 true 입니다(이미 적혔으면 false). */
        bool                       markUsedThisFrame( TSwapChain& swapChain ) { return VectorUtil::addUnique( _listFrame, &swapChain ); }
        bool                       isUsedThisFrame( const TSwapChain& swapChain ) const { return VectorUtil::contains( _listFrame, &swapChain ); }
        const vector<TSwapChain*>& getFrameList() const { return _listFrame; }
        void                       clearFrame() { _listFrame.clear(); }

        // ------------------------------------------------------------------------------
        // 3) 다음 프레임에 다시 만들 창 — 프레임 중간에 GPU 를 비우지 않는다
        // ------------------------------------------------------------------------------
        void                       markRebuild( TSwapChain& swapChain ) { (void)VectorUtil::addUnique( _listRebuild, &swapChain ); }
        const vector<TSwapChain*>& getRebuildList() const { return _listRebuild; }
        void                       clearRebuild() { _listRebuild.clear(); }

    private:
        mutable mutex                             _ownedMutex; ///< 게임 스레드의 `add` 와 렌더 스레드의 `collectOwned` 사이
        vector<unique_ptr<TSwapChain>> _listOwned SW_GUARDED_BY( _ownedMutex );
        vector<TSwapChain*>                       _listCollected; ///< `collectOwned` 가 낸 사본
        vector<TSwapChain*>                       _listFrame;
        vector<TSwapChain*>                       _listRebuild;
    };
} // namespace sw
