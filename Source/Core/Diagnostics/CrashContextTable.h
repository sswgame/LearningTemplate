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
#include "Core/Container/RingBuffer.h"
#include "Core/Container/string.h"
#include "Core/String/fixed_string.h"

namespace sw
{
    /**
     * @class CrashContextTable
     * @brief 크래시 리포트에 함께 적을 키-값을 고정 버퍼에 들고 있습니다.
     * @details 크래시 시점에는 힙을 믿을 수 없습니다. 접근 위반이 힙 손상에서 왔다면 그 안에서 하는 할당이 다시 죽습니다.
     *          그래서 값은 미리 고정 크기 문자열에 복사해 두고, 처리기는 읽기만 합니다.
     *          엔진 · 게임이 아무 스레드에서나 `set` 을 부르므로 칸은 seqlock 이다(빵부스러기 링과 같은 모양). 쓰기끼리는 잠금으로 한 줄로 세우고,
     *          크래시 경로는 잠그지 않고 읽으며 그 순간 쓰던 칸은 건너뛴다.
     */
    class SW_API CrashContextTable
    {
    public:
        /** @brief 키-값의 최대 개수입니다. */
        static constexpr uint32 kMaxEntry = 24;
        /** @brief 키 하나의 최대 길이입니다(넘으면 잘립니다). */
        static constexpr uint32 kMaxKeyLength = 32;
        /** @brief 값 하나의 최대 길이입니다(넘으면 잘립니다). 경로 하나가 들어가야 한다(`kLogFileKey`). */
        static constexpr uint32 kMaxValueLength = constant::file::kMaxPathSize;
        /**
         * @brief 이 세션의 로그가 고정 이름 파일(`-log-file`)이면 그 절대 경로를 담는 키입니다. 기본 로그는 세션 접미사(`LOG_…_<세션>.txt`)로 찾으므로 적지 않는다.
         * @details 크래시 묶음(`CrashReportSubsystem`)은 다음 실행에서 이 값으로 로그를 찾는다. 죽은 프로세스의 백엔드에 물을 수 없다.
         */
        static constexpr const utf8* kLogFileKey = "LogFile";
        // 엔진이 적는 키입니다. 보고 묶음 · 보고 서버가 글자로 찾으므로 쓰는 곳마다 리터럴로 다시 적지 않는다.
        static constexpr const utf8* kBuildKey                = "Build";
        static constexpr const utf8* kPlatformKey             = "Platform";
        static constexpr const utf8* kSymbolKey               = "SymbolKey";
        static constexpr const utf8* kBuildIDKey              = "BuildID";
        static constexpr const utf8* kGameKey                 = "Game";
        static constexpr const utf8* kRHIKey                  = "RHI";
        static constexpr const utf8* kGPUKey                  = "GPU";
        static constexpr const utf8* kScenarioKey             = "Scenario";
        static constexpr const utf8* kTestCaseKey             = "TestCase";
        static constexpr const utf8* kGPULastCompletedPassKey = "gpu_last_completed_pass";
        static constexpr const utf8* kGPULastPassKey          = "gpu_last_pass";
        static constexpr const utf8* kGPULastRecordedPassKey  = "gpu_last_recorded_pass";
        static constexpr const utf8* kGPULostBackendKey       = "gpu_lost_backend";
        /** @brief 위 키 전부입니다. 칸이 차면 `set` 이 조용히 버리므로, 키를 더해 표를 넘기면 아래 단언이 컴파일에서 멈춘다(뒤에 적는 Game · BuildID 가 소리 없이 빠지지 않게). */
        static constexpr const utf8* kArrEngineKey[] = { kLogFileKey, kBuildKey, kPlatformKey, kSymbolKey, kBuildIDKey, kGameKey, kRHIKey, kGPUKey, kScenarioKey, kTestCaseKey,
                                                         kGPULastCompletedPassKey, kGPULastPassKey, kGPULastRecordedPassKey, kGPULostBackendKey };

        struct Entry
        {
            fixed_string<kMaxKeyLength>   _key;
            fixed_string<kMaxValueLength> _value;
        };

        /** @brief 키를 넣거나 덮어씁니다. 공간이 없으면 조용히 버립니다(크래시 경로에서 실패를 키우지 않기 위해서입니다). 어느 스레드에서나 부른다. */
        void set( string_view key, string_view value );

        /** @brief 들어 있는 키 수입니다. */
        [[nodiscard]] uint32 getEntryCount() const { return _entryCount.load( std::memory_order_acquire ); }

        /**
         * @brief 들어 있는 항목을 넣은 순서로 @p visitor( const Entry& ) 에 넘깁니다. 그 순간 쓰던 칸은 건너뜁니다.
         * @details 할당 · 잠금이 없다(크래시 처리기가 부른다). 어느 스레드에서나 부른다.
         */
        template <typename TVisitor>
        void forEach( TVisitor&& visitor ) const
        {
            const uint32 entryCount = getEntryCount();
            for ( uint32 entryIndex = 0; entryIndex < entryCount; ++entryIndex )
            {
                Entry entry;
                if ( _arrCell[entryIndex].tryRead( entry ) )
                    visitor( static_cast<const Entry&>( entry ) );
            }
        }

    private:
        SpinLock                                     _writerLock;         ///< 쓰기끼리 한 줄로 세운다. 크래시 경로는 잡지 않는다
        fixed_string<kMaxKeyLength>                  _arrKey[kMaxEntry];  ///< 칸마다의 키. `_writerLock` 안에서만 읽고 쓴다(키 찾기가 칸을 통째로 복사하지 않게)
        SeqlockCell<Entry, SeqlockWriters::Multiple> _arrCell[kMaxEntry]; ///< 크래시 경로가 읽는 칸
        atomic<uint32>                               _entryCount{ 0 };    ///< 다 쓴 칸 수. 칸을 쓴 뒤에 올린다
    };
    static_assert( sizeof( CrashContextTable::kArrEngineKey ) / sizeof( CrashContextTable::kArrEngineKey[0] ) <= CrashContextTable::kMaxEntry, "every engine crash context key needs a slot" );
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
