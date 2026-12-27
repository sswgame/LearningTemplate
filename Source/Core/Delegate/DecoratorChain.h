/**
 * @file DecoratorChain.h
 * @brief 기본 구현 하나를 데코레이터 사슬로 감싸는 칸입니다. 감싸기를 더하는 쪽은 `Subscription` 을 쥐고, 놓으면 그 감싸기가 빠집니다.
 * @details 개발 기능(검증 · 계측)이 런타임 구현을 고치지 않고 앞에 끼어드는 자리다. 언리얼 RHI 검증 층(`FValidationRHI`)은 기동 때 한 번 감싸지만,
 *          여기서는 핫 리로드되는 개발 기능 DLL 이 붙고 떨어지므로 사슬을 프레임 경계에서만 다시 짓는다(`applyAtFrameBoundary`). 프레임 도중 `get` 이 바뀌지 않는다.
 *          빼기는 바로 사슬을 허문다. 감싸기 객체의 코드가 놓는 쪽 DLL 에 있어 DLL 이 내려가기 전에 지워야 하고, 모듈 언로드는 프레임 경계에서 일꾼을 비운 뒤다.
 *          허문 뒤 다음 경계까지 `get` 은 기본 구현이다.
 * @note 스레드: 더하기 · 빼기 · 경계 적용은 주인 스레드 하나에서 한다. 다른 스레드가 `get` 으로 받은 참조를 들고 있으면 주인이 경계에서 그 스레드를 먼저 비운다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    /**
     * @class DecoratorSlotImpl
     * @brief @p T 의 기본 구현 하나와 그것을 감싸는 데코레이터 사슬입니다. 쓰는 이름은 닫기를 맡는 래퍼의 별칭 `DecoratorChain` 이다.
     * @tparam T 감쌀 인터페이스입니다. 데코레이터는 안쪽 @p T 를 참조로 받아 같은 @p T 를 구현한다.
     */
    template <typename T>
    class DecoratorSlotImpl : public SubscriptionSource
    {
    public:
        /** @brief 안쪽 구현을 받아 그것을 감싼 데코레이터를 만듭니다. nullptr 을 돌려주면 이번 사슬에서 빠진다. */
        using FactoryDelegate = Delegate<unique_ptr<T>( T& inner )>;

        /** @param base 사슬의 맨 안쪽(이 칸보다 오래 산다) */
        explicit DecoratorSlotImpl( T& base )
            : _pBase{ &base }
            , _listEntry{}
            , _listBuilt{}
            , _lastID{ 0 }
            , _builtEntryCount{ 0 }
            , _bDirty{ SW_FALSE }
        {
        }
        DecoratorSlotImpl( const DecoratorSlotImpl& )            = delete;
        DecoratorSlotImpl& operator=( const DecoratorSlotImpl& ) = delete;

        /** @brief 지금 사슬의 맨 바깥입니다(데코레이터가 없으면 기본 구현). */
        T& get() const { return _listBuilt.empty() ? *_pBase : *_listBuilt.back()._pDecorator; }
        /** @brief 지금 사슬에 든 데코레이터 수입니다. */
        size_t getBuiltCount() const { return _listBuilt.size(); }
        /** @brief 더하거나 뺀 것이 아직 사슬에 들지 않았으면 true 입니다. */
        bool isDirty() const { return _bDirty == SW_TRUE; }

        /** @brief 감싸기 @p make 를 더합니다. 다음 `applyAtFrameBoundary` 에 사슬의 바깥 끝에 든다(먼저 더한 것이 안쪽). */
        [[nodiscard]] Subscription add( FactoryDelegate make )
        {
            SW_ASSERT( make.isBound() );
            _listEntry.push_back( Entry{ std::move( make ), ++_lastID } );
            _bDirty = SW_TRUE;
            return issueSubscription( _lastID );
        }

        /**
         * @brief 바뀐 것이 있으면 사슬의 아직 짓지 않은 바깥 몫을 짓습니다. 주인이 프레임 경계(읽는 쪽이 `get` 참조를 놓은 때)에서 부른다.
         * @details 이미 지은 안쪽 데코레이터는 그대로 둔다 — 하나를 더할 때마다 사슬 전체를 허물면 안쪽 데코레이터가 든 상태(검증 층의 기록)가 사라진다.
         *          빼기는 뺀 것부터 바깥을 이미 허물었다(`releaseSubscription`).
         * @return 사슬을 지었으면 true 입니다.
         */
        bool applyAtFrameBoundary()
        {
            if ( _bDirty == SW_FALSE )
                return false;
            T* pInner = _listBuilt.empty() ? _pBase : _listBuilt.back()._pDecorator.get();
            for ( size_t index = _builtEntryCount; index < _listEntry.size(); ++index )
            {
                unique_ptr<T> pDecorator = _listEntry[index]._make( *pInner );
                if ( pDecorator == nullptr )
                    continue;
                pInner = pDecorator.get();
                _listBuilt.push_back( BuiltLayer{ std::move( pDecorator ), _listEntry[index]._id } );
            }
            _builtEntryCount = _listEntry.size();
            _bDirty          = SW_FALSE;
            return true;
        }

    protected:
        /** @brief 닫기는 래퍼(`SubscriptionSourceOf`)가 먼저 한다. 사슬은 바깥부터 지운다. */
        ~DecoratorSlotImpl() override { removeLayersFrom( 0 ); }

        void releaseSubscription( uint64 id ) override
        {
            const optional<size_t> found = VectorUtil::findIndexBy<&Entry::_id>( _listEntry, id );
            if ( found.has_value() == false )
                return;
            const size_t index = *found;
            VectorUtil::removeAt( _listEntry, index );
            // 놓는 DLL 이 아직 올라 있을 때 그 코드의 객체를 지운다. 그 바깥은 뺀 것을 안쪽으로 참조하므로 함께 허물고, 안쪽은 남긴다.
            removeLayersFrom( id );
            _builtEntryCount = MathUtil::min( _builtEntryCount, index );
            _bDirty          = SW_TRUE;
        }

    private:
        /** @brief 구독 번호가 @p firstID 이상인 층을 바깥부터 지웁니다(번호는 더한 차례라 사슬의 바깥일수록 크다). */
        void removeLayersFrom( uint64 firstID )
        {
            while ( _listBuilt.empty() == false && _listBuilt.back()._id >= firstID )
            {
                _listBuilt.pop_back();
            }
        }

    private:
        struct Entry
        {
            FactoryDelegate _make;
            uint64          _id;
        };
        /** @brief 지은 층 하나와 그것을 만든 항목의 구독 번호입니다. */
        struct BuiltLayer
        {
            unique_ptr<T> _pDecorator;
            uint64        _id;
        };

        T*                 _pBase;
        vector<Entry>      _listEntry; ///< 더한 차례(안쪽 → 바깥)
        vector<BuiltLayer> _listBuilt; ///< 지은 사슬(안쪽 → 바깥)
        uint64             _lastID;
        size_t             _builtEntryCount; ///< 사슬에 든 앞쪽 항목 수(그 뒤 항목은 다음 경계에 짓는다)
        uint8              _bDirty : 1;
    };

    template <typename T>
    using DecoratorChain = SubscriptionSourceOf<DecoratorSlotImpl<T>>;
} // namespace sw
