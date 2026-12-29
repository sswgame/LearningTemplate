/**
 * @file SQLLocalStoreBackend.h
 * @brief 로컬 저장소 백엔드의 SQLite 구현입니다. 테이블 `sw_local_slot( slot, bytes, written_at_ms, previous_bytes )` 을 쓰며, 쓰기는 upsert 문 하나로 처리해 SQLite 의 원자성에 맡깁니다.
 * @details 마이그레이션은 `Content/common/resource/sql/local_store/` 에 있다. 서버 저장소와는 다른 DB 이고 번호 체계도 다르다. DB 파일은 `<루트>/localstore.db` 이다.
 *          기반 계층의 `LocalStoreBackendDesc` 에 "sqlite" 이름으로 등록한다. 등록은 모듈 수명을 따른다(`.cpp` 의 정적 `LocalStoreFactoryRegistration`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"

#include "Game/Framework/Runtime/Base/Save/Local/ILocalStoreBackend.h"

namespace sw
{
    class ISQLConnection;
    class LocalStoreLocation;

    /**
     * @class SQLLocalStoreBackend
     * @brief SQLite 백엔드입니다. `ThreadedLocalStore` 의 스레드에서만 호출합니다.
     */
    class SW_KIT_API SQLLocalStoreBackend final : public ILocalStoreBackend
    {
    public:
        static constexpr const utf8* kBackendName        = "sqlite";
        static constexpr const utf8* kMigrationFolder    = "common/sql/local_store";
        static constexpr const utf8* kDatabaseFileName   = "localstore.db";
        static constexpr string_view kMemoryDatabasePath = ":memory:"; ///< SQLite 의 메모리 데이터베이스 이름(메모리 자리 - `LocalStoreLocation::Type::Memory`)

        SQLLocalStoreBackend();
        ~SQLLocalStoreBackend() override;

        /** @brief @p databasePath(파일 경로나 `:memory:`)를 열고 마이그레이션을 적용합니다. 실패하면 false 와 실패 이유를 반환합니다. */
        [[nodiscard]] expected<void> initialize( string_view databasePath );

        LocalStoreResult readSlot( const string& slot, vector<uint8>& outEnvelopeBytes ) override;
        /** @brief 바로 앞 쓰기가 덮은 봉투다(`previous_bytes`). 저널은 반쪽 쓰기만 막고 밖에서 고친 DB · 장치 결함은 못 막으므로 파일 바닥처럼 한 세대를 남긴다. 한 번만 쓴 슬롯은 NotFound 다. */
        LocalStoreResult readPreviousSlot( const string& slot, vector<uint8>& outEnvelopeBytes ) override;
        LocalStoreResult writeSlot( const string& slot, const vector<uint8>& envelopeBytes ) override;
        LocalStoreResult eraseSlot( const string& slot ) override;
        LocalStoreResult listSlots( const string& groupPrefix, vector<LocalSlotEntry>& outListSlotInfo ) override;

        /** @brief 팩토리가 부르는 생성 함수입니다. 디스크 자리면 `<자리>/localstore.db`, 메모리 자리면 SQLite 메모리 데이터베이스를 엽니다. */
        static expected<unique_ptr<ILocalStoreBackend>> createForLocation( const LocalStoreLocation& location, string_view gameName );

    private:
        /** @brief 슬롯의 봉투 열 하나를 읽습니다. @p query 의 인자는 크기 상한 · 슬롯이고, 열은 (NULL 인가, 상한을 넘으면 NULL 인 바이트)다. */
        LocalStoreResult readEnvelopeColumn( string_view query, const string& slot, vector<uint8>& outEnvelopeBytes );

    private:
        unique_ptr<ISQLConnection> _connection;
    };
} // namespace sw
