/**
 * @file CrashContextTable.h
 * @brief 크래시 시점에 할당 없이 읽을 수 있도록 미리 채워 두는 저장소(키-값 · 최근 사건)입니다. 크래시 처리기(`CrashHandler`)가 하나씩 들고 있습니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/SeqlockCell.h"
#include "Core/Concurrency/SpinLock.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/string.h"
#include "Core/String/fixed_string.h"

namespace sw
{
    /**
     * @enum CrashContextKey
     * @brief 크래시 문맥 파일에 적는 키입니다. 닫힌 집합이라 키마다 칸이 하나씩 있다 — 칸이 차서 뒤에 적는 키가 빠지거나 키 글이 잘리는 일이 없다.
     * @details 보고 묶음 · 보고 서버가 키를 글자로 찾으므로 글자는 `CrashContextTable::getKeyName` 한 곳에만 둔다. 키를 더하면 그 표에도 한 줄을 더한다(컴파일이 본다).
     */
    enum class CrashContextKey : uint8
    {
        LogFile,              ///< 고정 이름 로그 파일(`-log-file`)의 절대 경로. 기본 로그는 세션 접미사(`LOG_…_<세션>.txt`)로 찾으므로 적지 않는다
        Build,                ///< 빌드 구성
        Platform,             ///< 플랫폼
        SymbolKey,            ///< 실행 파일의 심볼 열쇠
        BuildID,              ///< 올라온 모듈까지 접은 빌드 id
        Game,                 ///< 게임 이름
        RHI,                  ///< RHI 백엔드
        GPU,                  ///< GPU 어댑터 · 드라이버
        Scenario,             ///< 도는 시나리오
        TestCase,             ///< 도는 테스트 케이스
        GPULastCompletedPass, ///< 장치 소실 때 GPU 가 마지막으로 끝낸 패스
        GPULastPass,          ///< 장치 소실 때 GPU 가 시작한 마지막 패스
        GPULastRecordedPass,  ///< 장치 소실 때 마지막으로 기록한 패스
        GPULostBackend,       ///< 장치를 잃은 백엔드
        Count
    };

    /**
     * @class CrashContextTable
     * @brief 크래시 리포트에 함께 적을 키-값을 고정 버퍼에 들고 있습니다.
     * @details 크래시 시점에는 힙을 믿을 수 없습니다. 접근 위반이 힙 손상에서 왔다면 그 안에서 하는 할당이 다시 죽습니다.
     *          그래서 값은 미리 고정 크기 문자열에 복사해 두고, 처리기는 읽기만 합니다.
     *          엔진 · 게임이 아무 스레드에서나 `set` 을 부르므로 칸은 seqlock 이다(빵부스러기 링과 같은 모양). 키마다 칸이 하나라 쓰기끼리는 칸이 한 줄로 세우고,
     *          크래시 경로는 잠그지 않고 읽으며 그 순간 쓰던 칸은 건너뛴다.
     */
    class SW_API CrashContextTable
    {
    public:
        /** @brief 키 수입니다(칸 수). */
        static constexpr uint32 kKeyCount = static_cast<uint32>( kEnumCount<CrashContextKey> );
        /** @brief 값 하나의 최대 길이입니다(넘으면 잘립니다). 경로 하나가 들어가야 한다(`CrashContextKey::LogFile`). */
        static constexpr uint32 kMaxValueLength = constant::file::kMaxPathSize;

        /** @brief 크래시 경로가 받는 항목 하나입니다. 키 글자는 `getKeyName` 의 정적 글이다. */
        struct Entry
        {
            const utf8*                   _pKey{ nullptr };
            fixed_string<kMaxValueLength> _value;
        };

        /** @brief 키의 글자(문맥 파일 · 보고 묶음이 쓰고 읽는 이름)입니다. */
        static const utf8* getKeyName( CrashContextKey key ) { return kArrKeyName[key]; }

        /** @brief 키의 값을 넣거나 덮어씁니다(길면 잘린다). 어느 스레드에서나 부른다. */
        void set( CrashContextKey key, string_view value );

        /**
         * @brief 적힌 항목을 키 순서로 @p visitor( const Entry& ) 에 넘깁니다. 적지 않은 키와 그 순간 쓰던 칸은 건너뜁니다.
         * @details 할당 · 잠금이 없다(크래시 처리기가 부른다). 어느 스레드에서나 부른다.
         */
        template <typename TVisitor>
        void forEach( TVisitor&& visitor ) const
        {
            for ( const CrashContextKey key : EnumRange<CrashContextKey>{} )
            {
                Entry entry;
                if ( _arrCell[key].tryRead( entry._value ) )
                {
                    entry._pKey = getKeyName( key );
                    visitor( static_cast<const Entry&>( entry ) );
                }
            }
        }

    private:
        static constexpr auto kArrKeyName = makeKeyedEnumTable<CrashContextKey, const utf8*>( {
            {             CrashContextKey::LogFile,                 "LogFile"},
            {               CrashContextKey::Build,                   "Build"},
            {            CrashContextKey::Platform,                "Platform"},
            {           CrashContextKey::SymbolKey,               "SymbolKey"},
            {             CrashContextKey::BuildID,                 "BuildID"},
            {                CrashContextKey::Game,                    "Game"},
            {                 CrashContextKey::RHI,                     "RHI"},
            {                 CrashContextKey::GPU,                     "GPU"},
            {            CrashContextKey::Scenario,                "Scenario"},
            {            CrashContextKey::TestCase,                "TestCase"},
            {CrashContextKey::GPULastCompletedPass, "gpu_last_completed_pass"},
            {         CrashContextKey::GPULastPass,           "gpu_last_pass"},
            { CrashContextKey::GPULastRecordedPass,  "gpu_last_recorded_pass"},
            {      CrashContextKey::GPULostBackend,        "gpu_lost_backend"},
        } );

        /// 키마다의 값 칸. 크래시 경로가 읽는다
        EnumArray<CrashContextKey, SeqlockCell<fixed_string<kMaxValueLength>, SeqlockWriters::Multiple>> _arrCell;
    };
} // namespace sw

namespace sw
{
    /**
     * @class CrashBreadcrumbRing
     * @brief 크래시 직전의 최근 사건(빵부스러기: 텔레메트리 사건 · 게임 표지)을 고정 버퍼 링에 들고 있습니다. 크래시 때 할당 없이 파일로 씁니다.
     * @details 어느 스레드에서나 넣는다(`RingBuffer`). 크래시 경로는 잠그지 않고 읽고, 그 순간 쓰던 줄은 건너뛴다. Sentry 의 breadcrumbs 에 해당합니다.
     */
    class SW_API CrashBreadcrumbRing
    {
    public:
        static constexpr uint32 kMaxBreadcrumb = 32;
        static constexpr uint32 kMaxLength     = 160;

        /** @brief 한 줄을 넣습니다(길면 잘린다). 가장 오래된 것을 덮습니다. */
        void add( string_view text );
        /** @brief 다른 스레드가 쓰는 중이면 기다리지 않고 넣지 않습니다(false). */
        [[nodiscard]] bool addWithoutWaiting( string_view text );
        /** @brief 들어 있는 줄을 오래된 것부터 @p pOutText 에 줄바꿈으로 이어 씁니다. 할당하지 않습니다. 쓴 길이입니다. */
        uint32 writeText( utf8* pOutText, uint32 capacity ) const;

    private:
        RingBuffer<fixed_string<kMaxLength>, kMaxBreadcrumb, RingThreading::SeqlockMultipleWriters> _ring;
    };
} // namespace sw
