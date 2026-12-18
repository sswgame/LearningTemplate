/**
 * @file SQLTransaction.h
 * @brief 열린 SQL 트랜잭션 하나를 범위에 묶습니다. `commit` 하지 않고 범위를 나가면 ROLLBACK 합니다.
 * @details 실패 갈래마다 ROLLBACK 을 손으로 부르면 빠뜨린 갈래가 연결을 트랜잭션 안에 남긴다(그 워커의 다음 BEGIN 이 모두 진다).
 *          되돌리기는 소멸자에서 하므로, 실패 갈래가 `return unexpected( Error{ …, connection.getLastErrorText() } )` 로 돌려줄 값은 되돌리기가 오류 글을 바꾸기 전에 만들어진다.
 *          언리얼 `FScopedTransaction`, .NET `TransactionScope` 와 같은 자리다.
 */
#pragma once
#include "Game/Framework/Runtime/Base/SQL/ISQLDriver.h"

namespace sw
{
    /**
     * @class SQLTransaction
     * @brief BEGIN 이 성공한 연결을 받아 범위가 끝날 때 커밋되지 않았으면 되돌립니다.
     */
    class SQLTransaction
    {
    public:
        /** @brief @p connection 은 BEGIN 이 성공해 트랜잭션 안에 있어야 합니다. */
        explicit SQLTransaction( ISQLConnection& connection )
            : _connection{ connection }
            , _bOpen{ SW_TRUE }
        {
        }

        ~SQLTransaction()
        {
            if ( _bOpen != SW_FALSE )
                (void)_connection.executeScript( "ROLLBACK" ); // 이미 실패한 트랜잭션의 정리다 — 부르는 쪽은 원래 오류를 돌려준다
        }

        SQLTransaction( const SQLTransaction& )            = delete;
        SQLTransaction& operator=( const SQLTransaction& ) = delete;

        /**
         * @brief COMMIT 합니다. 실패하면 트랜잭션은 열린 것으로 남고 소멸자가 되돌립니다.
         * @details SQLite 의 COMMIT 은 잠금에 지면(SQLITE_BUSY) 트랜잭션을 연 채로 돌아온다 — 되돌리지 않으면 그 연결의 다음 BEGIN 이 "트랜잭션 안의 트랜잭션" 으로 진다.
         */
        [[nodiscard]] SQLResult commit()
        {
            const SQLResult result = _connection.executeScript( "COMMIT" );
            _bOpen                 = result != SQLResult::Ok ? SW_TRUE : SW_FALSE;
            return result;
        }

    private:
        ISQLConnection& _connection;
        uint8           _bOpen : 1;
    };
} // namespace sw
