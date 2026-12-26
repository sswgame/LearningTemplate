/**
 * @file SQLDriverRegistry.h
 * @brief 드라이버 이름으로 드라이버를 찾는 레지스트리입니다. 이 실행 파일에 포함된 드라이버만 있으며, 없는 이름은 분명한 이유와 함께 nullptr 을 반환합니다. 다른 드라이버로 대신하지 않습니다.
 * @details 드라이버는 등록을 손으로 부르지 않고 그 드라이버 `.cpp` 의 정적 `SQLDriverRegistration` 하나로 오른다. 모듈이 로드되면 오르고
 *          (SQLite 는 이 키트 Game_SQLStore, PostgreSQL 은 서버 키트 Game_Server_SQLStore), 이미지를 내릴 때 그 정적 등록 객체(구독)가
 *          그 이미지의 드라이버를 지운다. 핫 리로드가 옛 이미지의 언로드를 미뤄도 옛 드라이버가 남거나 새 등록을 지우지 않는다.
 *          어느 드라이버가 실행 파일에 포함되는지는 빌드 타깃이 정한다. Client 는 SQLite 만, Server 와 Game 은 둘 다 포함한다.
 *          모듈 서브시스템으로 옮기지 않는다. 표는 실행 상태가 아니라 "이 이미지들에 컴파일된 상태 없는 드라이버" 의 링크 목록이라(`SW_DEV_COMMAND` · `SW_BUILT_IN_ASSET_CACHE` 등록과 같은 단위,
 *          Godot `ClassDB` 의 모듈 등록 자리) 모듈 범위가 서기 전이나 범위가 없는 호스트(스키마 테스트의 데이터 종류 검사 · 서버 조립)에서도 같은 답을 내야 한다.
 *          그래서 다른 정적 링크 목록과 같은 이름 → 항목 표(`NamedEntryRegistry`)에 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/NamedEntryRegistry.h"

namespace sw
{
    class ISQLDriver;

    /** @brief 올라 있는 드라이버 한 줄입니다. 올린 등록 객체(`SQLDriverRegistration`)가 소유합니다. */
    struct SQLDriverEntry
    {
        static constexpr const utf8* kEntryKind = "SQL driver";

        ISQLDriver* _pDriver;

        SW_KIT_API const utf8* getEntryName() const;
        /** @brief 등록 목록입니다. 모듈 로더 스레드의 등록과 저장소를 여는 스레드의 찾기가 겹쳐 잠금을 든다. */
        SW_KIT_API static LockedRegistrationList<const SQLDriverEntry>& getEntries();
    };

    /**
     * @struct SQLDriverRegistry
     * @brief 드라이버 레지스트리입니다. 스레드 안전합니다. 올라 있는 이름 목록은 물려받은 `collectNames` 입니다.
     */
    struct SQLDriverRegistry : NamedEntryRegistry<SQLDriverEntry>
    {
        /** @brief 이름으로 찾습니다. 없으면 대상에 이 빌드 타깃과 있는 드라이버 목록을 담은 오류입니다. */
        [[nodiscard]] SW_KIT_API static expected<ISQLDriver*> findDriver( string_view driverName );
    };

    /**
     * @class SQLDriverRegistration
     * @brief 드라이버 하나를 이 객체가 사는 동안 레지스트리에 올립니다. 드라이버는 부르는 쪽이 소유하고(테스트의 가짜 드라이버) 등록 객체보다 오래 살아야 합니다.
     */
    class SQLDriverRegistration
    {
    public:
        explicit SQLDriverRegistration( ISQLDriver& driver, source_location site = source_location::current() )
            : _entry{ &driver }
            , _autoRegister{ &_entry, &SQLDriverRegistry::subscribeEntry, site }
        {
        }

        SQLDriverRegistration( const SQLDriverRegistration& )            = delete;
        SQLDriverRegistration& operator=( const SQLDriverRegistration& ) = delete;

    private:
        SQLDriverEntry                            _entry;        ///< 목록에 오르는 줄(이 등록 객체와 수명이 같다)
        StaticAutoRegister<const SQLDriverEntry*> _autoRegister; ///< 줄 다음에 만들어 줄보다 먼저 사라진다
    };

    /**
     * @class OwnedSQLDriverRegistration
     * @brief 드라이버 @p TDriver 하나를 만들어 소유하고 모듈 수명 동안 레지스트리에 올리는 정적 객체입니다. 드라이버 `.cpp` 의 `namespace sw` 에 하나 둡니다.
     * @details 드라이버가 등록보다 먼저 만들어지고 나중에 사라진다(멤버 순서). 드라이버에 닿는 길은 레지스트리의 이름 찾기뿐이다 — 드라이버를 꺼내는 정적 접근자를 두지 않는다.
     */
    template <class TDriver>
    class OwnedSQLDriverRegistration
    {
    public:
        explicit OwnedSQLDriverRegistration( source_location site = source_location::current() )
            : _driver{}
            , _registration{ _driver, site }
        {
        }

        OwnedSQLDriverRegistration( const OwnedSQLDriverRegistration& )            = delete;
        OwnedSQLDriverRegistration& operator=( const OwnedSQLDriverRegistration& ) = delete;

    private:
        mutable TDriver       _driver;       ///< 등록 객체는 const 정적이지만 드라이버는 연결을 연다(`openConnection` 은 const 가 아니다)
        SQLDriverRegistration _registration; ///< 드라이버 다음에 만들어 드라이버보다 먼저 사라진다
    };
} // namespace sw
