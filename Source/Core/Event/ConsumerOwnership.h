/**
 * @file ConsumerOwnership.h
 * @brief 비우며 꺼내는 큐(알림 버퍼)의 꺼내는 쪽을 하나로 정하는 소유권 기록(`ConsumerOwnership`)과 그 권한을 쥔 표(`ConsumerToken`)입니다. 스레드를 막는 잠금이 아니다.
 * @details 알림 버퍼는 꺼내면 비므로 두 곳이 꺼내면 서로의 알림을 가져간다. 그래서 버퍼를 가진 쪽(온라인 클라이언트 · `EventBuffer` 를 쓰는 규칙 모델)이 소유권 기록을 두고, 꺼내는 쪽은 `claim` 으로 얻은 표를 들고 있어야만 꺼낼 수 있다.
 *          이미 다른 표가 있으면 `claim` 이 false 이므로 두 번째 붙이기는 호출한 쪽이 오류로 알게 된다. 표는 복사 · 이동하지 않고, 클라이언트와 표 중 어느 쪽이 먼저 소멸해도 서로를 안전하게 놓는다.
 *          한 스레드(게임 스레드)용이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class ConsumerOwnership;

    /**
     * @class ConsumerToken
     * @brief 꺼내기 권한을 쥔 표입니다. 꺼내는 쪽(모델)이 멤버로 둡니다.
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
     * @brief 꺼내기 권한을 한 표에만 줍니다.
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
} // namespace sw
