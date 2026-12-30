#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/MemoryBackend.h"
#include "Core/Registry/RegistrationChain.h"
#include "Core/String/StringBuilder.h"

namespace sw
{
    namespace
    {
        /// @brief 목록이 저장소를 키울 때 기준선 때 저장소를 보관하는지입니다(`RegistrationListBase::setStorageKeptOnGrowth`). 각 목록이 자기 소유자 잠금 안에서 읽는다. 상수 초기화다.
        atomic<bool> s_bStorageKeptOnGrowth{ false };

        /**
         * @struct StaticRegistrationState
         * @brief 살아 있는 정적 등록자 목록(`getLiveAutoRegisters`)의 잠금과, 겹친 이름으로 거절된 정적 등록의 수 · 앞의 몇 줄입니다.
         * @details 시작 단계가 거절 줄을 읽어 로드 오류로 멈춘다(`RegistrationListBase::collectRejectedStaticRegistrations`). 정적 초기화 중에 쓰므로 할당하지 않는 고정 칸이고 상수 초기화다 —
         *          칸은 한 번 쓰면 바꾸지 않는다(수가 칸을 넘으면 수만 센다).
         */
        struct StaticRegistrationState
        {
            static constexpr uint32 kKeptLineCount = 16;
            static constexpr uint32 kLineBytes     = 512;
            spin_lock               _liveLock; ///< `getLiveAutoRegisters` 의 목록을 지킨다
            spin_lock               _rejectedLock;
            uint32                  _rejectedCount{ 0 };
            utf8                    _arrRejectedLine[kKeptLineCount][kLineBytes]{};
        };

        StaticRegistrationState s_staticRegistration; // 모든 멤버가 상수 초기화다

        /**
         * @brief 살아 있는 정적 등록자입니다. 오른 차례이고 `_liveLock` 안에서만 만집니다.
         * @details 함수 정적이라 첫 등록자의 생성자가 짓는다. 등록자보다 먼저 완성되므로 등록자보다 늦게 사라진다(다른 TU · DLL 의 정적 초기화가 먼저 와도 같다).
         *          버퍼는 `Memory` 를 지나지 않는다 — 기준선 뒤에 오른 모듈이 키운 버퍼가 종료 누수로 잡히지 않고, 잠금 안의 할당이 할당 관찰자를 부르지 않는다.
         */
        vector<const StaticAutoRegisterSite*, MemoryBackendAllocator<const StaticAutoRegisterSite*>>& getLiveAutoRegisters()
        {
            static vector<const StaticAutoRegisterSite*, MemoryBackendAllocator<const StaticAutoRegisterSite*>> s_listLive;
            return s_listLive;
        }

        /// @brief 이 스레드가 지금 올리는 중인 정적 등록자(등록 함수를 부르는 동안만). 정적 초기화와 모듈 등록은 이미지를 올리는 스레드에서 돈다.
        thread_local const StaticAutoRegisterSite* t_pActiveAutoRegister{ nullptr };

        /** @brief `파일(줄)` 글입니다. 모르는 자리는 `(unknown site)` 입니다. */
        string describeRegistrationSite( const optional<source_location>& site )
        {
            if ( site.has_value() == false || site->line() == 0 )
                return "(unknown site)";
            StringBuilder<constant::buffer::kMax512> siteBuilder;
            siteBuilder.appendFormat( "%#(%#)", site->file_name(), site->line() );
            return siteBuilder.toString();
        }

        /** @brief 겹친 정적 등록 한 줄을 세고, 칸이 남았으면 적습니다. */
        void recordRejectedStaticRegistration( string_view line )
        {
            scoped_lock<spin_lock> lock{ s_staticRegistration._rejectedLock };
            const uint32           slot = s_staticRegistration._rejectedCount++;
            if ( slot >= StaticRegistrationState::kKeptLineCount )
                return;
            const size_t length = MathUtil::min<size_t>( line.size(), StaticRegistrationState::kLineBytes - 1 );
            Memory::copy( s_staticRegistration._arrRejectedLine[slot], line.data(), length );
            s_staticRegistration._arrRejectedLine[slot][length] = '\0';
        }

        /** @brief 겹친 이름 하나를 두 자리와 함께 알립니다. @p bStatic 이면 정적 등록 거절로 센다(시작 단계가 로드 오류로 멈춘다). */
        void reportDuplicateName( const utf8* pWhat, string_view name, const optional<source_location>& existing, const optional<source_location>& rejected, bool bStatic )
        {
            StringBuilder<constant::buffer::kMax1024> line;
            line.appendFormat( "%# '%#' is registered twice - first at %#, again at %# (keeping the first)", pWhat, name, describeRegistrationSite( existing ),
                               describeRegistrationSite( rejected ) );
            SW_LOG_ERROR_ID( "Registration.DuplicateName", "%#", line.c_str() );
            if ( bStatic )
                recordRejectedStaticRegistration( line.view() );
        }
    } // namespace

    StaticAutoRegisterSite::StaticAutoRegisterSite( const void* pItem, source_location site ) noexcept
        : StaticAutoRegisterSite{ pItem, site, ScopedModuleLibraryLoad::isActive() ? ModuleObjectAutoRegister::AttachTiming::Deferred : ModuleObjectAutoRegister::AttachTiming::Immediate }
    {
    }

    StaticAutoRegisterSite::StaticAutoRegisterSite( const void* pItem, source_location site, ModuleObjectAutoRegister::AttachTiming attachTiming ) noexcept
        : ModuleObjectAutoRegister{ attachTiming }
        , _pItem{ pItem }
        , _site{ site }
        , _attachTiming{ attachTiming }
    {
        scoped_lock<spin_lock> lock{ s_staticRegistration._liveLock };
        getLiveAutoRegisters().push_back( this );
    }

    StaticAutoRegisterSite::~StaticAutoRegisterSite()
    {
        scoped_lock<spin_lock> lock{ s_staticRegistration._liveLock };
        auto&                  listLive = getLiveAutoRegisters();
        // 정적 객체는 만든 차례의 거꾸로 사라진다 — 뒤에서부터 찾으면 대개 첫 칸이다.
        const optional<size_t> liveIndex = VectorUtil::findLastIndexIf( listLive, [this]( const StaticAutoRegisterSite* pSite )
        { return pSite == this; } );
        if ( liveIndex.has_value() )
            VectorUtil::removeAt( listLive, *liveIndex );
    }

    const StaticAutoRegisterSite* StaticAutoRegisterSite::beginRegistration() const
    {
        const StaticAutoRegisterSite* const pPrevious = t_pActiveAutoRegister;
        t_pActiveAutoRegister                         = this;
        return pPrevious;
    }

    void StaticAutoRegisterSite::endRegistration( const StaticAutoRegisterSite* pPrevious )
    {
        t_pActiveAutoRegister = pPrevious;
    }

    optional<source_location> StaticAutoRegisterSite::findActiveRegistrationSite()
    {
        if ( t_pActiveAutoRegister == nullptr )
            return nullopt;
        return t_pActiveAutoRegister->_site;
    }

    optional<source_location> StaticAutoRegisterSite::findSiteOf( const void* pItem )
    {
        if ( pItem == nullptr )
            return nullopt;
        scoped_lock<spin_lock> lock{ s_staticRegistration._liveLock };
        const auto&            listLive  = getLiveAutoRegisters();
        const optional<size_t> liveIndex = VectorUtil::findLastIndexIf( listLive, [pItem]( const StaticAutoRegisterSite* pSite )
        { return pSite->_pItem == pItem; } );
        if ( liveIndex.has_value() == false )
            return nullopt;
        return listLive[*liveIndex]->_site;
    }

    vector<string> RegistrationListBase::collectRejectedStaticRegistrations()
    {
        uint32 count = 0;
        {
            scoped_lock<spin_lock> lock{ s_staticRegistration._rejectedLock };
            count = s_staticRegistration._rejectedCount;
        }
        // 수보다 앞의 칸은 다시 쓰지 않는다 — 잠금 밖에서 읽어도 된다(잠금 안에서 할당하지 않는다).
        vector<string> listLine;
        for ( uint32 slot = 0; slot < count && slot < StaticRegistrationState::kKeptLineCount; ++slot )
        {
            listLine.emplace_back( s_staticRegistration._arrRejectedLine[slot] );
        }
        if ( count > StaticRegistrationState::kKeptLineCount )
        {
            StringBuilder<constant::buffer::kMax128> moreBuilder;
            moreBuilder.appendFormat( "(+%# more - see the Registration.DuplicateName log lines)", count - StaticRegistrationState::kKeptLineCount );
            listLine.push_back( moreBuilder.toString() );
        }
        return listLine;
    }

    void RegistrationUtil::reportDevRegistrationMissing( const utf8* pTargetName )
    {
        FatalFormat::reportFatalError( "The registration target '%#' is empty in a development build - the host does not link the development module that registers it (EngineDev, DevTools)", pTargetName );
    }

    void RegistrationUtil::reportSecondSingle( const utf8* pTypes, const utf8* pFirstName, const utf8* pSecondName )
    {
        FatalFormat::reportFatalError( "Two %# are registered (%#, %#) - one platform build links one", pTypes, pFirstName, pSecondName );
    }

    void RegistrationUtil::reportRejected( RegistrationResult result, const utf8* pWhat, string_view name, const void* pExistingItem, DuplicateNamePolicy policy )
    {
        switch ( result )
        {
            case RegistrationResult::DuplicateName:
            {
                // 정적 등록자가 올리는 중이면 시작 때의 겹침이다 — 두 자리를 찍고 센다. 실행 중 손으로 부른 등록(테스트가 일부러 겹치는 것)은 세지 않는다.
                const optional<source_location> rejected = StaticAutoRegisterSite::findActiveRegistrationSite();
                reportDuplicateName( pWhat, name, StaticAutoRegisterSite::findSiteOf( pExistingItem ), rejected, rejected.has_value() );
                if ( policy == DuplicateNamePolicy::Fatal )
                    FatalFormat::reportFatalError( "%# '%#' is registered twice (see the Registration.DuplicateName line) - this table does not run with one of them dropped", pWhat, name );
                return;
            }
            case RegistrationResult::EmptyName:
            {
                SW_LOG_ERROR_ID( "Registration.EmptyName", "%# was registered with an empty name - ignored", pWhat );
                return;
            }
            case RegistrationResult::NullItem:
            {
                // 필수 칸이 빈 등록(`NamedEntryRegistry` 의 `isEntryValid`)도 이 줄이라 어느 항목인지 이름을 함께 적는다.
                SW_LOG_ERROR_ID( "Registration.NullItem", "%# '%#' was registered as null or with a required field missing - ignored", pWhat, name );
                return;
            }
            case RegistrationResult::Added:
            case RegistrationResult::AlreadyPresent:
            {
                return;
            }
        }
    }

    bool RegistrationListBase::setStorageKeptOnGrowth( bool bKeep )
    {
        return s_bStorageKeptOnGrowth.exchange( bKeep, std::memory_order_relaxed );
    }

    bool RegistrationListBase::isStorageKeptOnGrowth()
    {
        return s_bStorageKeptOnGrowth.load( std::memory_order_relaxed );
    }
} // namespace sw
