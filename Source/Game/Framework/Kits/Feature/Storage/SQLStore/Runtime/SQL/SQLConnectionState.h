/**
 * @file SQLConnectionState.h
 * @brief SQL 드라이버 연결이 함께 쓰는 마지막 오류 글과 살아 있음 상태입니다.
 * @details 연결 클래스가 멤버로 든다(기반 클래스로 두지 않아 `ISQLConnection` 아래 상속 단계가 늘지 않는다). 드라이버 결과 코드를 `SQLResult` 로 바꾸는 일과
 *          드라이버가 주는 오류 글은 드라이버마다 달라 각 드라이버에 남는다.
 */
#pragma once
#include "Core/Container/string.h"

#include "Game/Framework/Runtime/Base/SQL/ISQLDriver.h"

namespace sw
{
    /**
     * @class SQLConnectionState
     * @brief 연결 하나의 마지막 오류 글과 끊김 여부입니다. 연결을 쓰는 워커 스레드 하나만 만집니다.
     */
    class SQLConnectionState
    {
    public:
        /** @brief 호출 하나를 시작합니다. 성공한 호출은 오류 글이 비어 있다(`ISQLConnection::getLastErrorText`). */
        void beginCall() { _lastError.clear(); }

        /** @brief 드라이버 글보다 앞서는 오류 글을 적습니다. 뒤따르는 `finish` 가 덮지 않습니다. */
        void setError( string_view text ) { _lastError = string( text ); }

        /**
         * @brief 호출의 결과 @p result 를 돌려줍니다. 실패면 앞서 적은 글이 없을 때 @p pDriverMessage 를 오류 글로 두고, 끊김이면 연결을 죽은 것으로 둡니다.
         * @details 끊김을 기록해야 풀이 그 연결을 버리고 다시 연다. @p pDriverMessage 는 nullptr 이어도 된다.
         */
        SQLResult finish( SQLResult result, const utf8* pDriverMessage )
        {
            if ( result == SQLResult::Ok )
                return result;
            if ( _lastError.empty() && pDriverMessage != nullptr )
                _lastError = pDriverMessage;
            if ( result == SQLResult::ConnectionLost )
                _bAlive = SW_FALSE;
            return result;
        }

        const utf8* getLastErrorText() const { return _lastError.c_str(); }
        bool        isAlive() const { return _bAlive == SW_TRUE; }

    private:
        string _lastError{};
        uint8  _bAlive{ SW_TRUE };
    };
} // namespace sw
