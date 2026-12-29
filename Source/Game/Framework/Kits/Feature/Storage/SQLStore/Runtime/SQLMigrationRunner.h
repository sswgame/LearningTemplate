/**
 * @file SQLMigrationRunner.h
 * @brief 마이그레이션 실행기입니다. 번호가 붙은 SQL 을 차례로 적용하고 `sw_schema_migration` 에 기록합니다.
 * @details 스키마는 SQL 에만 있으므로 이 키트에 둔다. 메모리 구현과 캐시에는 스키마가 없다.
 *          파일 이름은 `NNNN_이름.sql`(공통) 또는 `NNNN_이름.<드라이버>.sql`(방언 분기)이다. 방언 분기 파일은 같은 번호의 공통 파일 대신 쓴다. 번호는 0부터 빈틈없이 매긴다.
 *          목록의 원본은 폴더 옆 `migrations.xml` 이다(`<SQLMigrationList><Migration name="0000_records" compatibility="Backward" /></SQLMigrationList>`, 적용 순서대로 `NNNN_이름`).
 *          Shipping 은 SQL 을 팩에서 읽는데 팩에는 폴더 목록이 없어서, 실행기는 폴더를 훑지 않고 목록의 이름으로 `AssetIO` 에서 읽는다(낱개 · 팩 · 절대 경로가 한 길).
 *          원본 폴더가 디스크에 있으면(개발 · 테스트 · CI) 목록에 없는 `.sql` 이 있는지 대조해 오류로 멈춘다 — 목록에 빠뜨린 마이그레이션이 조용히 건너뛰어지지 않는다.
 *          토큰 `{{blob}}`, `{{keytext}}`, `{{autoid}}` 를 방언에 맞게 치환한다.
 *          이미 적용된 파일의 체크섬이 지금 파일과 다르면 거절한다. 적용된 파일은 고치지 말고 새 번호를 쓴다.
 *          모두 한 트랜잭션으로 처리하므로 중간에 실패하면 아무것도 적용되지 않는다.
 *          서버 여러 대가 동시에 시작해도 방언의 테이블 락으로 하나만 적용한다.
 *          `compatibility` 는 필수다: `Backward` 는 이 번호를 모르는 옛 빌드가 계속 돌아도 되는 확장(표 · 열 더하기), `Breaking` 은 옛 빌드를 멈춰야 하는 변경(지우기 · 이름 바꾸기 · 옛 빌드가 지키지 못하는 불변식)이다.
 *          Breaking 으로 적용한 번호는 `sw_schema_breaking` 에 남고, 옛 빌드는 모르는 번호 중 그 표에 있는 것이 있을 때만 기동을 거절한다(순차 배포 — expand/contract).
 *          체크섬은 줄 끝을 LF 로 맞춘 원문으로 계산한다. 그래서 Windows 와 리눅스 체크아웃이 같은 DB 를 쓸 수 있다. Flyway 와 Rails 마이그레이션과 같은 방식이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct SQLDialect;

    class ISQLConnection;
    class ISQLDriver;

    /**
     * @struct SQLMigrationRunner
     * @brief 마이그레이션을 읽고 적용합니다.
     */
    REFLECT( DevReflect )
    struct SW_KIT_API SQLMigrationRunner
    {
        REFLECT_BODY( DevReflect );
        /** @brief 마이그레이션 하나입니다. 번호, 이름, 원문(토큰 치환 전, 줄 끝은 LF)을 가집니다. */
        struct Migration
        {
            string _name;
            string _sql;
            int32  _version;
            uint8  _bBreaking : 1; ///< 목록의 `compatibility="Breaking"` 이다. 이 번호를 모르는 옛 빌드는 기동을 거절한다

            Migration()
                : _name{}
                , _sql{}
                , _version{ 0 }
                , _bBreaking{ SW_FALSE }
            {
            }
        };

        /** @brief 마이그레이션 폴더의 목록 파일 이름입니다. */
        static constexpr const utf8* kListFileName = "migrations.xml";

        /**
         * @brief 에셋 폴더 @p folder(`common/sql/service_store`. OS 경로는 `AssetPaths::mountDiskDomain` 으로 붙여 id 로 준다)의 목록(`migrations.xml`)대로 `.sql` 을 읽어 @p driverName 에 맞게 고릅니다.
         * @return 목록을 못 읽거나, 번호가 0 부터 빈틈없이 이어지지 않거나, 그 드라이버의 파일이 없거나, 디스크 폴더에 목록에 없는 `.sql` 이 있으면 false 를 반환합니다.
         */
        [[nodiscard]] static expected<void> loadMigrations( string_view folder, string_view driverName, vector<Migration>& outListMigration );
        /**
         * @brief 원본 폴더 @p folder 가 디스크에 있으면 그 안의 방언 분기 파일(`NNNN_이름.<드라이버>.sql`)이 가리키는 드라이버 이름을 @p inoutListName 에 겹치지 않게 더합니다.
         * @details 팩에는 폴더가 없어 더할 것이 없다. 드라이버 등록 표(`SQLDriverRegistry`)에 없는 드라이버(서버 키트가 실리지 않은 실행 파일의 PostgreSQL)의
         *          방언 분기도 목록 검사가 보게 한다.
         * @return 폴더를 읽지 못하면 false 를 반환합니다.
         */
        [[nodiscard]] static expected<void> collectDialectDriverNames( string_view folder, vector<string>& inoutListName );
        /**
         * @brief @p folder 의 마이그레이션을 @p driver 에 맞게 읽고(`loadMigrations`), 연결을 열고, 적용합니다(`apply`). 적용을 마친 연결을 돌려줍니다.
         * @details 서버 저장소와 로컬 슬롯 저장소가 함께 쓰는 기동 순서다. 하나라도 실패하면 그 이유이고 연결은 닫힌다.
         */
        [[nodiscard]] static expected<unique_ptr<ISQLConnection>> openAndApply( ISQLDriver& driver, string_view folder, string_view connection, string_view secret,
                                                                                UnixMilliseconds now );

    private:
        /** @brief 아직 적용하지 않은 마이그레이션을 적용하고, 적용된 것은 체크섬을 확인합니다. 이 목록에 없는 번호가 적용돼 있으면(더 새 빌드의 스키마) 그중 Breaking 이 있을 때 거절하고, 모두 Backward 면 경고 뒤 돕니다. 실패하면 아무것도 적용하지 않고 false 를 반환합니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static expected<void> apply( ISQLConnection& connection, const vector<Migration>& listMigration, UnixMilliseconds now );
        FUNCTION( TestCallable )
        static string substituteTokens( string_view sql, const SQLDialect& dialect );
        /** @brief FNV-1a 64비트 해시를 16진 문자열로 반환합니다. 대소문자를 구분합니다. */
        FUNCTION( TestCallable )
        static string computeChecksum( string_view sql );
    };
} // namespace sw
