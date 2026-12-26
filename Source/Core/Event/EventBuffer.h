/**
 * @file EventBuffer.h
 * @brief 시뮬레이션이 한 걸음 동안 쌓고 게임이 프레임마다 가져가는 알림 버퍼(`pollEvents` 의 몸통)와, 꺼내는 쪽을 하나로 정하는 표(`ConsumerOwnership` · `ConsumerToken`)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw
{
    class ConsumerOwnership;

    /**
     * @class ConsumerToken
     * @brief 버퍼를 꺼내 갈 권한을 쥔 표입니다. 꺼내는 쪽(모델)이 멤버로 둡니다.
     */
    class ConsumerToken
    {
    public:
        ConsumerToken() = default;
        ~ConsumerToken() { release(); }
        ConsumerToken( const ConsumerToken& )            = delete;
        ConsumerToken& operator=( const ConsumerToken& ) = delete;

        /** @brief 쥔 권한을 놓습니다. 쥔 것이 없으면 아무것도 하지 않습니다. */
        void release();

    private:
        friend class ConsumerOwnership;
        ConsumerOwnership* _pConsumerOwnership{ nullptr };
    };

    /**
     * @class ConsumerOwnership
     * @brief 버퍼를 꺼내 가는 쪽을 한 표로 정합니다. 스레드를 기다리게 하는 잠금이 아니라 한 스레드(게임 스레드)용 소유권 표시입니다.
     * @details 버퍼는 꺼내면 비므로 두 곳이 꺼내면 서로의 알림을 가져간다. 이미 다른 표가 있으면 `claim` 이 기다리지 않고 false 라 두 번째로 붙은 쪽이 그 자리에서 안다.
     *          버퍼와 표 중 어느 쪽이 먼저 소멸해도 서로를 놓는다.
     */
    class ConsumerOwnership
    {
    public:
        ConsumerOwnership() = default;
        ~ConsumerOwnership()
        {
            if ( _pHolder != nullptr )
                _pHolder->_pConsumerOwnership = nullptr;
        }
        ConsumerOwnership( const ConsumerOwnership& )            = delete;
        ConsumerOwnership& operator=( const ConsumerOwnership& ) = delete;

        /**
         * @brief @p token 에 꺼내기 권한을 줍니다. 이미 @p token 가 쥐고 있으면 true 이고, 다른 표가 쥐고 있으면 false 입니다(어서션도 남깁니다).
         * @details @p token 가 다른 버퍼의 권한을 쥐고 있으면 그것은 먼저 놓습니다.
         */
        [[nodiscard]] bool claim( ConsumerToken& token )
        {
            if ( _pHolder == &token )
                return true;
            if ( _pHolder != nullptr )
            {
                SW_ASSERT( false && "A drain queue can be drained by one holder only" );
                return false;
            }
            token.release();
            _pHolder                  = &token;
            token._pConsumerOwnership = this;
            return true;
        }
        /** @brief @p token 가 이 버퍼의 권한을 쥐고 있는지입니다. */
        bool isHeldBy( const ConsumerToken& token ) const { return _pHolder == &token; }
        /** @brief 누군가 권한을 쥐고 있는지입니다. */
        bool hasHolder() const { return _pHolder != nullptr; }

    private:
        friend class ConsumerToken;
        ConsumerToken* _pHolder{ nullptr };
    };

    inline void ConsumerToken::release()
    {
        if ( _pConsumerOwnership == nullptr )
            return;
        _pConsumerOwnership->_pHolder = nullptr;
        _pConsumerOwnership           = nullptr;
    }

    /**
     * @class EventBuffer
     * @brief 알림을 쌓고(`push`) 받는 쪽 목록 끝에 넘긴 뒤 비웁니다(`takeAll`). 프레임마다 할당하지 않습니다.
     * @details 받는 목록이 비어 있으면 두 저장소를 맞바꿔 복사 없이 넘깁니다 — 받는 쪽이 같은 목록을 비워 다시 쓰면 두 버퍼가 번갈아 돌고,
     *          쌓이는 쪽은 받는 쪽이 쓰던 용량을 물려받습니다. 받는 목록에 이미 있으면 그 뒤에 옮겨 붙입니다(여러 곳의 알림을 한 목록에 모으는 쪽 — 복사하지 않는다).
     *          받는 쪽이 없어도 되는 알림은 상한이 있는 `NotificationBuffer` 로 든다 — 상한 없는 이 버퍼는 놓치면 안 되는 것(끝난 요청 · 명령)과 소유 쪽이 늘 비우는 것만 쓴다.
     *          언리얼 `TQueue` 를 프레임마다 비우는 용도 · 유니티 이벤트 큐와 같은 역할이지만 스레드 안전하지 않습니다 — 한 스레드(게임 스레드)용입니다.
     * @code
     *     void RTSSimulation::pushEvent( ... ) { _eventBuffer.push( event ); }
     *     void RTSSimulation::pollEvents( vector<RTSEvent>& outListEvent ) { _eventBuffer.takeAll( outListEvent ); }
     * @endcode
     */
    template <typename T, size_t kMaxPending = 0>
    class EventBuffer
    {
    public:
        static constexpr size_t kNotificationMaxPending = 16384; ///< `NotificationBuffer` 의 상한 — 한 프레임의 알림은 닿지 않는 개수

        EventBuffer() = default;
        // 복사 · 이동은 쌓인 알림만 옮긴다 — 꺼내기 권한 표(`_consumerOwnership`)는 복사본에 따라가지 않는다(복사본은 아무도 안 쥔 새 큐).
        EventBuffer( const EventBuffer& other )
            : _listPending{ other._listPending } {}
        EventBuffer( EventBuffer&& other ) noexcept
            : _listPending{ std::move( other._listPending ) } {}
        EventBuffer& operator=( const EventBuffer& other )
        {
            _listPending = other._listPending;
            return *this;
        }
        EventBuffer& operator=( EventBuffer&& other ) noexcept
        {
            _listPending = std::move( other._listPending );
            return *this;
        }

        void push( const T& event )
        {
            dropOldestIfFull();
            _listPending.push_back( event );
        }
        void push( T&& event )
        {
            dropOldestIfFull();
            _listPending.push_back( std::move( event ) );
        }

        /**
         * @brief 꺼내는 쪽을 @p outToken 하나로 정합니다. 이미 다른 표가 쥐고 있으면 false 입니다(어서션도 남깁니다). 표를 쥔 큐는 표 없는 `takeAll` 가 어서션에 걸립니다.
         * @details 여러 화면 · 시스템이 같은 규칙 모델을 붙일 수 있는 큐는 이 표로 막는다. 소유 컴포넌트 하나가 비우는 큐는 표 없는 `takeAll` 를 그대로 쓴다.
         */
        [[nodiscard]] bool claim( ConsumerToken& outToken ) { return _consumerOwnership.claim( outToken ); }

        /** @brief 표를 쥔 쪽이 꺼냅니다. @p token 가 이 큐의 표가 아니면 어서션이고 꺼내지 않습니다(0). 나머지는 표 없는 `takeAll` 와 같습니다. */
        size_t takeAll( const ConsumerToken& token, vector<T>& outList )
        {
            if ( _consumerOwnership.isHeldBy( token ) == false )
            {
                SW_ASSERT( false && "Claim the drain queue before draining it" );
                return 0; // 릴리스에서도 다른 쪽의 알림을 가져가지 않는다
            }
            return moveTo( outList );
        }

        /**
         * @brief 쌓인 알림을 @p outList 끝에 넘기고 비웁니다. @p outList 가 비어 있으면 저장소를 맞바꿉니다(복사 없음). 표를 쥔 큐에는 쓸 수 없습니다.
         * @return 넘긴 개수입니다. 버려도 된다. `pollX` 가 개수를 따로 센 뒤 꺼내면 두 값이 갈릴 자리가 생기므로 이 값을 그대로 돌려준다.
         */
        size_t takeAll( vector<T>& outList )
        {
            SW_ASSERT( _consumerOwnership.hasHolder() == false && "This drain queue has a claimed consumer; drain it with its token" );
            return moveTo( outList );
        }

        /**
         * @brief 쌓인 알림을 꺼내 버퍼가 든 목록으로 돌려줍니다. 다음 `takeAll` 까지 유효합니다. 순회 중에 쌓은 알림은 다음 번에 나옵니다.
         * @details 받는 쪽이 칸을 두고 비워 `takeAll` 로 받던 모양(clear → poll → 순회)을 대신합니다. 여러 곳의 알림을 한 목록에 모으는 쪽은 `takeAll` 를 씁니다. 표를 쥔 큐에는 쓸 수 없습니다.
         */
        [[nodiscard]] const vector<T>& takeAll()
        {
            SW_ASSERT( _consumerOwnership.hasHolder() == false && "This drain queue has a claimed consumer; drain it with its token" );
            _listTaken.clear();
            _listTaken.swap( _listPending );
            return _listTaken;
        }

        /** @brief 쌓인 알림을 버립니다(용량은 둔다). */
        void clear() { _listPending.clear(); }

        /** @brief 마지막에 쌓은 알림입니다 — 쌓은 뒤 항목을 덧붙일 때 씁니다. 비어 있으면 안 됩니다. */
        T&               getLast() { return _listPending.back(); }
        bool             isEmpty() const { return _listPending.empty(); }
        size_t           getCount() const { return _listPending.size(); }
        const vector<T>& getPending() const { return _listPending; }

    private:
        /** @brief 상한(@p kMaxPending, 0 이면 없음)에 닿았으면 오래된 절반을 버립니다 — 쌓기 하나의 비용은 그대로다(절반마다 한 번 옮긴다). */
        void dropOldestIfFull()
        {
            if constexpr ( kMaxPending > 0 )
            {
                if ( _listPending.size() >= kMaxPending )
                    _listPending.erase( _listPending.begin(), _listPending.begin() + static_cast<ptrdiff_t>( kMaxPending - kMaxPending / 2 ) );
            }
        }

        size_t moveTo( vector<T>& outList )
        {
            const size_t movedCount = _listPending.size();
            if ( outList.empty() )
            {
                outList.swap( _listPending ); // 비어 있던 저장소(용량 그대로)가 이쪽으로 온다
                return movedCount;
            }
            // 옮긴다 — 알림이 글 · 목록을 들면 복사는 할당이고, 넘긴 뒤 이쪽 것은 어차피 지운다
            outList.insert( outList.end(), std::make_move_iterator( _listPending.begin() ), std::make_move_iterator( _listPending.end() ) );
            _listPending.clear();
            return movedCount;
        }

    private:
        vector<T>         _listPending;
        vector<T>         _listTaken; ///< `takeAll` 이 돌려준 목록. 복사 · 이동에 따라가지 않는다(지난 꺼냄의 것이다)
        ConsumerOwnership _consumerOwnership;
    };

    /**
     * @brief 받는 쪽이 없어도 되는 알림의 버퍼입니다 — 아무도 꺼내지 않으면 최근 것만 남기고 버려 끝없이 쌓이지 않는다.
     * @details 규칙 모델(지갑 · 도시 · 시합)은 화면 · 게임이 듣지 않아도 알림을 낸다(개척 마을이 도시 알림을 꺼내지 않아 판이 도는 동안 쌓이기만 했다). 언리얼 델리게이트 · Godot 시그널은 받는
     *          쪽이 없으면 쌓지 않고, Bevy `Events` 는 두 걸음만 남긴다 — 여기서는 걸음을 모르는 순수 모델이라 개수로 끊는다. 프레임마다 꺼내는 쪽은 상한에 닿지 않는다.
     */
    template <typename T>
    using NotificationBuffer = EventBuffer<T, EventBuffer<T>::kNotificationMaxPending>;

    /**
     * @brief `NotificationBuffer` 를 쌓는 쪽(온라인 클라이언트)이 밖에 내주는 꺼내기 전용 창구입니다. 쌓기 · 비우기는 열지 않습니다.
     * @details 클라이언트마다 `claimX` · `pollX` 짝을 따로 적던 것을 이 형식 하나로 대신한다. 꺼내는 쪽은 `claim` 으로 표를 받아 `takeAll` 에 넘긴다(표 규칙은 `ConsumerOwnership`).
     *          창구는 버퍼를 참조로 쥐므로 받은 자리에서 바로 쓴다(클라이언트보다 오래 들지 않는다).
     */
    template <typename T>
    class NotificationPoller
    {
    public:
        explicit NotificationPoller( NotificationBuffer<T>& buffer )
            : _buffer{ buffer }
        {
        }

        /** @brief 꺼낼 권한을 @p outToken 에 받습니다. 이미 다른 표가 있으면 false 입니다(알림을 서로 가져가는 일을 막는다). */
        [[nodiscard]] bool claim( ConsumerToken& outToken ) const { return _buffer.claim( outToken ); }
        /** @brief 쌓인 알림을 @p outList 끝에 넘기고 비웁니다. @p token 는 `claim` 으로 받은 표여야 합니다(아니면 어서션이고 꺼내지 않습니다). */
        size_t takeAll( const ConsumerToken& token, vector<T>& outList ) const { return _buffer.takeAll( token, outList ); }

    private:
        NotificationBuffer<T>& _buffer;
    };
} // namespace sw
