#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/ScopedDisallowDiskIO.h"
#include "Core/Concurrency/mutex.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/DedicatedWorker.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/Shader/Compile/IShaderBytecodeProvider.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionLibrary.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    ShaderCompileDesc ShaderCacheSubsystem::makeLiveCompileDesc( const ShaderCompileDesc& desc, bool bDebugCodegen )
    {
        // 기본(최적화 코드젠)은 쿠킹과 같은 바이트라 그림이 셰이더를 어디서 얻었느냐(캐시 · 컴파일 · 쿠킹본)나 빌드 구성에 달리지 않는다 — 골든 비교가 그것에 기댄다.
        // 디버그 코드젠은 진단 정책이 켤 때만이다(언리얼 `r.Shaders.Optimize=0` 과 같은 자리). 깃발은 부르는 쪽이 사본으로 넘긴다 — 워커가 진단 정책을 직접 읽지 않는다.
        ShaderCompileDesc liveDesc = desc;
        if ( bDebugCodegen )
            liveDesc._bDebugCodegen = SW_TRUE;
        return liveDesc;
    }

    ShaderCacheSubsystem::LoadOperation::LoadOperation( ShaderCacheSubsystem* pCache, const ShaderCompileDesc& desc, string cacheKey, uint64 replaceCountAtStart )
        : AssetLoadOperation{ "Shader", desc._source.str(), ShaderCacheSubsystem::kSubsystemMemoryTag }
        , _pCache{ pCache }
        , _desc{ desc }
        , _cacheKey{ std::move( cacheKey ) }
        , _replaceCountAtStart{ replaceCountAtStart }
        , _pResult{}
    {
    }

    expected<void> ShaderCacheSubsystem::LoadOperation::runLoad()
    {
        shared_ptr<const ShaderCompileResult> pResult = _pCache->loadOrCompile( _desc, _cacheKey, _replaceCountAtStart );
        {
            // 이 로드 작업의 칸일 때만 뺀다(캐시를 비운 뒤 같은 요청이 새 로드 작업을 넣었을 수 있다).
            scoped_lock<mutex> lock{ _pCache->_mutexCache };
            const auto         it       = _pCache->_mapLoading.find( _cacheKey );
            const bool         bOwnSlot = it != _pCache->_mapLoading.end() && ( it->second.expired() || it->second.lock().get() == this );
            if ( bOwnSlot )
                _pCache->_mapLoading.erase( it );
            // 읽는 동안 재컴파일이 이 항목을 바꿨다(핫 리로드) — 이 로드는 옛 소스를 읽었을 수 있어 바뀐 항목을 답으로 쓴다. 칸을 빼는 것과 한 잠금이라 합류한 요청도 새 답을 받는다.
            const auto entryIt = _pCache->_mapCache.find( _cacheKey );
            if ( entryIt != _pCache->_mapCache.end() && entryIt->second._replaceSerial > _replaceCountAtStart )
                pResult = entryIt->second._pResult;
        }
        expected<void> loaded = {};
        if ( pResult->_bSuccess == false )
            loaded = unexpected( Error{ Error::Type::ExternalFailure, "the shader could not be compiled or found", pResult->_errorMessage } ); // 컴파일러 글은 대상(앞 `Error::kDetailCapacity` 바이트)
        _pResult = std::move( pResult );
        return loaded;
    }

    struct ShaderCacheSubsystem::LoadThread
    {
        /** @brief 로드 스레드에 넘기는 일입니다 — 부른 스레드가 끝을 기다리므로 그 스택의 것을 가리킨다. */
        struct Job
        {
            const Delegate<void()>* _pBody{ nullptr };
            atomic<uint32>*         _pDone{ nullptr };
        };

        mutex                _mutex; ///< 띄우기를 한 번으로 줄인다(부르는 스레드가 여럿일 수 있다)
        DedicatedWorker<Job> _worker;

        void process( Job& job, bool /*bStopping*/ )
        {
            // 받은 일은 멈추는 중에도 끝까지 돈다 — 부른 스레드가 기다린다
            ( *job._pBody )();
            job._pDone->store( 1, std::memory_order_release );
            Futex::wakeAll( *job._pDone );
        }
    };

    ShaderCacheSubsystem::ShaderCacheSubsystem()
        : _pProvider{}
        , _reflectionManifests{}
        , _mapCache{}
        , _mapLoading{}
        , _mapFailedLoad{}
        , _mutexCache{}
        , _enginePolicy{}
        , _replaceCount{ 0 }
        , _mutexRequestLog{}
        , _requestLog{}
        , _requestLogPath{}
        , _setEditedSource{}
        , _configReloadedSubscription{}
        , _memoryHitCount{}
        , _providerLoadCount{}
        , _compileBusy{}
        , _compileRetryDialog{}
        , _mutexRetryDialog{}
        , _listSkippedRetryKey{}
        , _pLoadThread{ make_unique<LoadThread>() }
        , _bEditCompileAllowed{ SW_TRUE }
        , _bLiveDebugCodegen{ SW_FALSE }
        , _bRecordsRequests{ SW_FALSE }
    {
    }

    ShaderCacheSubsystem::~ShaderCacheSubsystem()
    {
        shutdown();
    }

    bool ShaderCacheSubsystem::initialize()
    {
        // 콘텐츠 정책은 기동 때 정해지고(에셋 매니저 - 이 서브시스템이 그 뒤에 선다) 실행 중 바뀌지 않는다 - 공급자를 한 번 고른다.
        // 디버그 코드젠도 여기(기동 스레드)서 한 번 뜬다 — 컴파일 워커는 공급자가 든 사본만 본다.
        _bLiveDebugCodegen      = RenderDiagnostics::get()._bShaderDebugCodegen == SW_TRUE ? SW_TRUE : SW_FALSE;
        const bool bInitialized = AssetIO::getContentSource() == ContentSource::Cooked ? initializeWithProvider( make_unique<CookedShaderBytecodeProvider>() )
                                                                                       : initializeWithProvider( make_unique<RuntimeShaderBytecodeProvider>( isRuntimeDebugCodegen(), RuntimeShaderBytecodeProvider::kSessionSpan ) );
        if ( bInitialized == false )
            return false;
        // 셰이더에 들어가는 설정 값은 여기(기동 스레드)와 다시 읽기 알림(게임 스레드)에서만 뜬다 — 컴파일 워커는 요청에 실린 사본만 본다.
        ConfigSubsystem* const pConfigManager = engine::EngineScopeUtil::findSubsystem<ConfigSubsystem>();
        if ( pConfigManager == nullptr )
        {
            SW_LOG_ERROR_ID( "ShaderCacheSubsystem.NoConfigManager", "ShaderCacheSubsystem needs the Config subsystem - the engine settings that shaders read come from it" );
            return false;
        }
        const ShaderEnginePolicy policy = ShaderEnginePolicy::capture();
        {
            scoped_lock<mutex> lock{ _mutexCache };
            _enginePolicy = policy;
        }
        _configReloadedSubscription = pConfigManager->onConfigReloaded().add( SW_DELEGATE_METHOD( Delegate<void( const hashed_string& )>, &ShaderCacheSubsystem::onConfigReloaded, this ) );
        // 굽지 않은 요청은 소스 정책에서만 적는다. 쿠킹본에 없는 셰이더는 굽기가 아니라 쿠킹 계획의 결함이다.
        _bRecordsRequests = AssetIO::getContentSource() == ContentSource::Cooked ? SW_FALSE : SW_TRUE;
        return true;
    }

    void ShaderCacheSubsystem::onConfigReloaded( const hashed_string& configTypeName )
    {
        if ( configTypeName != EngineConfig::StaticType()->_fullyQualifiedName )
            return;
        const ShaderEnginePolicy policy = ShaderEnginePolicy::capture();
        scoped_lock<mutex>       lock{ _mutexCache };
        _enginePolicy = policy;
    }

    optional<ShaderEnginePolicy> ShaderCacheSubsystem::findEnginePolicy() const
    {
        scoped_lock<mutex> lock{ _mutexCache };
        return _enginePolicy;
    }

    bool ShaderCacheSubsystem::initializeWithProvider( unique_ptr<IShaderBytecodeProvider>&& pProvider )
    {
        if ( pProvider == nullptr )
        {
            SW_LOG_ERROR_ID( "ShaderCacheSubsystem.NoProvider", "ShaderCacheSubsystem needs a bytecode provider (cooked or live) - not initialized" );
            return false;
        }
        clearCache();
        _memoryHitCount.reset();
        _providerLoadCount.reset();
        _pProvider = std::move( pProvider );
        return true;
    }

    span<const utf8* const> ShaderCacheSubsystem::getSubsystemDependencies() const
    {
        // 콘텐츠 정책(`AssetIO::getContentSource`)은 에셋 매니저의 초기화가 정한다. 셰이더에 들어가는 설정 값은 Config 에서 뜬다.
        static constexpr const utf8* kArrDependency[] = { AssetManager::kSubsystemName, ConfigSubsystem::kSubsystemName };
        return kArrDependency;
    }

    void ShaderCacheSubsystem::shutdown()
    {
        _configReloadedSubscription.reset();
        _pLoadThread->_worker.stop();
        waitForLoadsInFlight();
        clearCache();
        // 리플렉션 매니페스트도 셰이더 층이 종료될 때 같이 비운다(백엔드 교체로 다시 서면 새 백엔드의 매니페스트를 읽는다). 소멸자에서도 불리므로 서브시스템 칸을 거치지 않는다.
        _reflectionManifests.clear();
        _pProvider.reset(); // 진행 중인 로드를 모두 기다린 뒤다
    }

    string ShaderCacheSubsystem::makeCacheKey( const ShaderCompileDesc& desc )
    {
        // 구분자는 경로 · 식별자 · define 값에 올 수 없는 줄바꿈이다 — `_` 로 이으면 값 `1_B=1` 하나와 define 둘(`A=1`, `B=1`)이 같은 키가 됐다.
        constexpr utf8                           kSeparator = '\n';
        StringBuilder<constant::buffer::kMax256> sb;
        sb.append( desc._source.str() ).append( kSeparator ).append( desc._entryPoint ).append( kSeparator ).append( static_cast<int32>( desc._stage ) ).append( kSeparator ).append( static_cast<int32>( desc._targetFormat ) );
        sb.append( kSeparator ).append( desc._bDebugCodegen != SW_FALSE ? "dbg" : "opt" );
        for ( const string& define : ShaderCooker::makeCanonicalDefines( desc._listDefine ) )
        {
            sb.append( kSeparator ).append( define );
        }
        return string( sb.c_str(), sb.size() );
    }

    ShaderCacheSubsystem::Handle ShaderCacheSubsystem::request( const ShaderCompileDesc& desc )
    {
        return requestWith( desc, TaskExecutionThread::Worker );
    }

    ShaderCacheSubsystem::Handle ShaderCacheSubsystem::requestWith( const ShaderCompileDesc& desc, TaskExecutionThread placement )
    {
        const ScopedMemoryTag     memoryScope{ kSubsystemMemoryTag }; // 로드 작업과 진행 중 표는 요청한 쪽이 아니라 캐시의 것이다
        string                    cacheKey = makeCacheKey( desc );
        shared_ptr<LoadOperation> pOperation;
        {
            scoped_lock<mutex> lock{ _mutexCache };
            const auto         it = _mapLoading.find( cacheKey );
            if ( it != _mapLoading.end() )
                pOperation = it->second.lock();
            if ( pOperation != nullptr )
                return Handle{ std::move( pOperation ) };
            // 인메모리 적중도 로드 단계가 본다 — 적중인지는 소스 해시를 구해야 알고, 그 계산(파일 읽기)은 잠금 밖에서 한다.
            pOperation            = sw::make_shared<LoadOperation>( this, makeLoadDescLocked( desc ), cacheKey, _replaceCount );
            _mapLoading[cacheKey] = pOperation;
        }
        AssetLoadOperation::startLoad( pOperation, placement );
        return Handle{ std::move( pOperation ) };
    }

    ShaderCompileDesc ShaderCacheSubsystem::makeLoadDescLocked( const ShaderCompileDesc& desc ) const
    {
        // 로드 워커는 설정을 직접 읽지 않는다(제자리 덮기의 울타리는 렌더 스레드만 기다린다). 실행 중 컴파일의 적중 판정도 이 사본이 없으면 늘 빗나간다.
        ShaderCompileDesc loadDesc = desc;
        loadDesc._enginePolicy     = _enginePolicy;
        return loadDesc;
    }

    void ShaderCacheSubsystem::runOnLoadThread( const Delegate<void()>& body )
    {
        // 임시 — 이 함수와 `ScopedDisallowDiskIO` 를 지우기 전에, 렌더 패킷에서 셰이더를 기다리는 자리가 남았는지 실행으로 확인한다. 결정적 실행은 같은 프레임에서 앞단을 기다리는 것이 설계라 뺀다.
        SW_PROFILE_SCOPE( "RT.Shader.loadWait" );
        SW_LOG_ASSERT( DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame(), "렌더 패킷이 셰이더를 읽거나 컴파일하며 기다린다 - 부른 자리의 PSO 앞단을 워커로 옮긴다" );
        atomic<uint32> done{ 0 };
        {
            scoped_lock<mutex> lock{ _pLoadThread->_mutex };
            if ( _pLoadThread->_worker.isRunning() == false )
                _pLoadThread->_worker.start( EngineThreadAccess::getKey(), "ShaderLoad", SW_DELEGATE_METHOD( DedicatedWorker<LoadThread::Job>::ProcessDelegate, &LoadThread::process, _pLoadThread.get() ) );
            LoadThread::Job             job{ &body, &done };
            [[maybe_unused]] const bool bAccepted = _pLoadThread->_worker.submit( job );
            SW_ASSERT( bAccepted ); // 방금 띄웠거나 돌고 있다 — 멈추기는 렌더 스레드가 멈춘 뒤(`shutdown`)다
        }
        while ( done.load( std::memory_order_acquire ) == 0 )
        {
            Futex::wait( done, 0 );
        }
    }

    shared_ptr<const ShaderCompileResult> ShaderCacheSubsystem::getOrCompile( const ShaderCompileDesc& desc )
    {
        // 로드는 셰이더 소스 지문 · DDC · 쿠킹본을 읽는다 — 디스크를 만지지 않는 스레드(렌더 스레드의 패킷)는 로드 스레드에 맡기고 기다린다.
        if ( ScopedDisallowDiskIO::isActive() )
        {
            shared_ptr<const ShaderCompileResult> pResult;
            runOnLoadThread( SW_DELEGATE_LAMBDA( Delegate<void()>, [this, &desc, &pResult]()
            { pResult = getOrCompile( desc ); } ) );
            return pResult;
        }
        // 메모리 적중은 로드 작업을 만들지 않고 이 자리에서 답한다. 판정은 로드 단계와 같다(공급자의 isCurrent). 예전에는 적중에도 작업 생성 · 동기 로드 구간(GT.Load.sync)을 지나
        // 실시간 정책의 머티리얼 리플렉션마다 Asset.Material.Upload 안에 겹쳐 잡혔다. 빗나가면 아래 로드 작업이 다시 보고 컴파일한다.
        {
            const string                          cacheKey = makeCacheKey( desc );
            shared_ptr<const ShaderCompileResult> pCached;
            ShaderCompileDesc                     currentDesc;
            {
                scoped_lock<mutex> lock{ _mutexCache };
                const auto         iter = _mapCache.find( cacheKey );
                if ( iter != _mapCache.end() )
                {
                    pCached     = iter->second._pResult;
                    currentDesc = makeLoadDescLocked( desc );
                }
            }
            if ( pCached != nullptr && takeMemoryHit( *pCached, currentDesc ) ) // 이 길은 `GT.Load.sync` 밖이다
                return pCached;
        }
        const Handle handle = requestWith( desc, TaskExecutionThread::CallingThread );
        handle.getOperation()->wait();
        // 실패도 결과를 돌려준다 — 부르는 쪽이 컴파일 오류 문구를 드러낸다.
        const shared_ptr<const ShaderCompileResult>& pResult = handle.getOperation()->getResult();
        if ( pResult != nullptr )
            return pResult;
        shared_ptr<ShaderCompileResult> pFailed = sw::make_shared<ShaderCompileResult>();
        pFailed->_bSuccess                      = false;
        pFailed->_errorMessage                  = handle.getError();
        return pFailed;
    }

    bool ShaderCacheSubsystem::takeMemoryHit( const ShaderCompileResult& cached, const ShaderCompileDesc& desc )
    {
        // 동기 로드(`GT.Load.sync`) 안의 몫을 가른다 — 실행 중 컴파일의 적중 판정은 기록의 include 마다 파일을 찾고 도장을 본다.
        SW_PROFILE_SCOPE( "Shader.memoryHitCheck" );
        if ( getProvider().isCurrent( cached, desc ) == false )
            return false;
        _memoryHitCount.add();
        return true;
    }

    void ShaderCacheSubsystem::waitForLoadsInFlight()
    {
        vector<shared_ptr<LoadOperation>> listLoading;
        {
            scoped_lock<mutex> lock{ _mutexCache };
            for ( const auto& [key, weakOperation] : _mapLoading )
            {
                shared_ptr<LoadOperation> pOperation = weakOperation.lock();
                if ( pOperation != nullptr )
                    listLoading.push_back( std::move( pOperation ) );
            }
        }
        for ( const shared_ptr<LoadOperation>& pOperation : listLoading )
        {
            pOperation->wait();
        }
    }

    const IShaderBytecodeProvider& ShaderCacheSubsystem::getProvider() const
    {
        if ( _pProvider == nullptr )
            FatalFormat::reportFatalError( "ShaderCacheSubsystem is used before initialize chose the bytecode provider (cooked or live)" );
        return *_pProvider;
    }

    shared_ptr<const ShaderReflectionData> ShaderCacheSubsystem::loadReflection( const ShaderCompileDesc& desc )
    {
        // 공급자가 매니페스트 · 컴파일 결과를 읽는다(`getOrCompile` 과 같은 이유).
        if ( ScopedDisallowDiskIO::isActive() )
        {
            shared_ptr<const ShaderReflectionData> pReflection;
            runOnLoadThread( SW_DELEGATE_LAMBDA( Delegate<void()>, [this, &desc, &pReflection]()
            { pReflection = loadReflection( desc ); } ) );
            return pReflection;
        }
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        return getProvider().loadReflection( *this, desc );
    }

    shared_ptr<const ShaderCompileResult> ShaderCacheSubsystem::loadOrCompile( const ShaderCompileDesc& desc, const string& inCacheKey, uint64 replaceCountAtStart )
    {
        const ScopedMemoryTag          memoryScope{ kSubsystemMemoryTag };
        const IShaderBytecodeProvider& provider = getProvider();
        string                         cacheKey = inCacheKey;

        // 0) 인메모리 캐시 조회 — 공급자가 지금도 맞다고 할 때만(실행 중 컴파일은 기록의 입력이 모두 그대로인지). 파일을 보는 일이라 잠금 밖에서 한다.
        // 항목은 결과 포인터만 꺼낸다 — 요청 · 바이트코드를 베끼지 않는다.
        shared_ptr<const ShaderCompileResult> pCached;
        {
            scoped_lock<mutex> lock{ _mutexCache };
            const auto         iter = _mapCache.find( cacheKey );
            if ( iter != _mapCache.end() )
                pCached = iter->second._pResult;
        }
        const bool bCached = pCached != nullptr;
        if ( bCached && takeMemoryHit( *pCached, desc ) )
            return pCached;

        // 1) 공급자 — 쿠킹본 정책은 팩의 쿠킹본, 소스 정책은 셰이더 DDC 에 구워 둔 것.
        _providerLoadCount.add();
        const ShaderCompileKey* pCompileKey = nullptr;
        ShaderCompileResult     result;
        {
            SW_PROFILE_SCOPE( "Shader.providerLoad" );
            ScopedBusyTime busy{ _compileBusy };
            // 사용자가 고친 소스만 컴파일한다. 그 밖의 요청은 구워 둔 것만 쓴다(사용자 결정 2026-12-27).
            pCompileKey = findCompileKeyFor( desc._source );
            result      = pCompileKey != nullptr ? provider.compile( *pCompileKey, desc ) : provider.load( desc );
            // 마지막 성공 판이 없는 실패만 묻는다(있으면 아래가 그 판으로 그린다). 창이 떠 있는 시간도 컴파일 시간으로 센다 — 행 감시 · 자동화 시한이 이 몫을 뺀다.
            if constexpr ( build::kShipping == false )
            {
                const bool bNoLastSuccess = bCached == false || pCached->_bSuccess == false;
                // 작업 도메인(그래프 창의 미리보기)은 치는 중인 본문이라 묻지 않는다 — 글자마다 창이 뜨고, 오류 글은 그래프 창이 보인다. 굽지 않은 요청은 컴파일이 진 것이 아니라 묻지 않는다.
                const bool bCompileFailed = result._bSuccess == false && result._bNotBaked == false;
                const bool bNeedsDialog   = bNoLastSuccess && AssetPaths::isScratchAssetID( desc._source.str() ) == false;
                if ( bCompileFailed && bNeedsDialog )
                    result = retryFailedCompile( provider, desc, cacheKey, std::move( result ) );
            }
        }
        // 낡은 항목이 있으면(편집하다 깨진 소스) 마지막 성공 판으로 그린다 — 언리얼 · 유니티도 컴파일이 깨진 셰이더는 이전 판을 쓴다. 오류는 위에서 이미 남겼다.
        const bool bKeepLastGood = result._bSuccess == false && bCached && pCached->_bSuccess;
        if ( bKeepLastGood )
        {
            SW_LOG_WARNING_ID( "ShaderCacheSubsystem.KeptLastGoodShader", "Shader '%#' (%#) has no result for its current source - keeping the last compiled version", desc._source.c_str(), desc._entryPoint.c_str() );
            return pCached;
        }
        shared_ptr<const ShaderCompileResult> pResult = sw::make_shared<const ShaderCompileResult>( std::move( result ) );
        // 굽지 않아 진 요청과 편집하며 컴파일한 요청을 적는다. 다음 굽기가 모든 백엔드의 것을 굽는다.
        if ( pResult->_bNotBaked || pCompileKey != nullptr )
            recordRequest( desc, pResult->_record._key );
        ScopedDeferredLog  deferredLog; // 아래 잠금 안에서 남기는 줄은 잠금을 놓은 뒤 나간다
        scoped_lock<mutex> lock{ _mutexCache };
        if ( pResult->_bSuccess == false )
        {
            const bool bFirstMiss = pResult->_bNotBaked && ContainerUtil::contains( _mapFailedLoad, cacheKey ) == false;
            if ( bFirstMiss )
            {
                SW_LOG_ERROR_ID( "ShaderCacheSubsystem.ShaderNotBaked", "Shader '%#' (%#, %#, define: %#): %#", desc._source.str(), desc._entryPoint, ShaderCooker::getSubfolderForFormat( desc._targetFormat ),
                                 StringUtil::join( ShaderCooker::makeCanonicalDefines( desc._listDefine ), " " ), pResult->_errorMessage );
            }
            _mapFailedLoad.insert_or_assign( std::move( cacheKey ), FailedLoad{ desc, pResult->_errorMessage } );
            return pResult;
        }
        _mapFailedLoad.erase( cacheKey );
        // 읽는 동안 재컴파일이 바꾼 항목은 덮지 않는다(답은 `LoadOperation::runLoad` 가 그 항목으로 바꾼다).
        const auto iter = _mapCache.find( cacheKey );
        if ( iter != _mapCache.end() && iter->second._replaceSerial > replaceCountAtStart )
            return pResult;
        _mapCache.insert_or_assign( std::move( cacheKey ), Entry{ desc, 0, pResult } );
        return pResult;
    }

    ShaderCompileResult ShaderCacheSubsystem::retryFailedCompile( const IShaderBytecodeProvider& provider, const ShaderCompileDesc& desc, const string& cacheKey, ShaderCompileResult failed )
    {
        ShaderCompileRetryDelegate* const pfnDialog = _compileRetryDialog.get();
        if ( pfnDialog == nullptr )
            return failed;
        ShaderCompileResult result = std::move( failed );
        while ( result._bSuccess == false )
        {
            ShaderCompileRetryAction action = ShaderCompileRetryAction::Skip;
            {
                // 잠금은 창에만 건다. 다시 컴파일하는 동안 다른 워커의 실패가 창을 띄워도 된다.
                scoped_lock<mutex> lock{ _mutexRetryDialog };
                if ( VectorUtil::contains( _listSkippedRetryKey, cacheKey ) )
                    return result;
                action = pfnDialog( desc, result._errorMessage );
                if ( action == ShaderCompileRetryAction::Skip )
                    _listSkippedRetryKey.push_back( cacheKey );
            }
            if ( action == ShaderCompileRetryAction::Skip )
                return result;
            // 실패한 컴파일은 DDC 에 남지 않으므로 다시 얻기는 소스를 다시 읽어 컴파일한다(고친 글이 전에 컴파일한 글이면 DDC 에 맞는다).
            SW_LOG_INFO_ID( "ShaderCacheSubsystem.RetryCompile", "Shader '%#' (%#): compiling again (retry)", desc._source.c_str(), desc._entryPoint.c_str() );
            // 창의 "다시" 는 사용자가 시킨 컴파일이다.
            const ShaderCompileKey* const pKey = findEditCompileKey();
            result                             = pKey != nullptr ? provider.compile( *pKey, desc ) : provider.load( desc );
        }
        return result;
    }

    const ShaderCompileKey* ShaderCacheSubsystem::findEditCompileKey() const
    {
        static const ShaderCompileKey s_key{};
        return _bEditCompileAllowed.load( std::memory_order_relaxed ) != SW_FALSE ? &s_key : nullptr;
    }

    const ShaderCompileKey* ShaderCacheSubsystem::findCompileKeyFor( const ShaderSourceID& source ) const
    {
        const ShaderCompileKey* const pKey = findEditCompileKey();
        // 디버그 코드젠은 사람이 인자로 켜는 진단이고 그 바이트는 굽지 않는다.
        const bool bNeverBaked = isRuntimeDebugCodegen() || AssetPaths::isScratchAssetID( source.str() );
        if ( pKey == nullptr || bNeverBaked )
            return pKey;
        scoped_lock<mutex> lock{ _mutexCache };
        return ContainerUtil::contains( _setEditedSource, source.str() ) ? pKey : nullptr;
    }

    void ShaderCacheSubsystem::allowCompile( const ShaderCompileKey& /*key*/, const ShaderSourceID& source )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        scoped_lock<mutex>    lock{ _mutexCache };
        _setEditedSource.insert( source.str() );
    }

    void ShaderCacheSubsystem::recordRequest( const ShaderCompileDesc& desc, uint64 dependencyKey )
    {
        // 작업 도메인의 소스는 이 실행과 함께 사라져 다음 굽기가 풀지 못한다.
        if ( _bRecordsRequests == SW_FALSE || AssetPaths::isScratchAssetID( desc._source.str() ) )
            return;
        ScopedDeferredLog  deferredLog; // 잠금 안의 파일 쓰기가 남기는 줄은 잠금을 놓은 뒤 나간다
        scoped_lock<mutex> lock{ _mutexRequestLog };
        if ( _requestLog.add( desc, dependencyKey ) == false )
            return;
        // 실행마다 새 파일이다. 여러 백엔드가 함께 돌고, 굽기가 읽은 파일만 지운다.
        if ( _requestLogPath.empty() )
            _requestLogPath = FileUtil::reserveUniquePath( ShaderRequestLog::getFolderPath().join( to_string( Process::getCurrentProcessID() ) ), ShaderRequestLog::kFileExtension, FileEntryType::File );
        if ( FileUtil::writeFile( _requestLogPath, ShaderRequestLog::makeAppendText( desc, dependencyKey ), FileUtil::WriteParams{ FileUtil::WriteParams::Mode::Append } ).has_value() == false )
            SW_LOG_WARNING_ID( "ShaderCacheSubsystem.RequestLogNotWritten", "Could not write the shader request log '%#' - the next bake does not cover this run", _requestLogPath.str() );
    }

    void ShaderCacheSubsystem::clearCache()
    {
        unordered_map<string, Entry> mapRetired; // 바이트코드는 잠금을 놓은 뒤 푼다
        scoped_lock<mutex>           lock{ _mutexCache };
        std::swap( mapRetired, _mapCache );
        _mapFailedLoad.clear();
    }

    void ShaderCacheSubsystem::collectCompiledDescs( vector<ShaderCompileDesc>& outListDesc ) const
    {
        scoped_lock<mutex> lock{ _mutexCache };
        outListDesc.clear();
        outListDesc.reserve( _mapCache.size() );
        for ( const auto& entry : _mapCache )
        {
            // 파일 경로가 없는 항목은 다시 컴파일할 수 없다.
            if ( entry.second._desc._source.isEmpty() == false )
                outListDesc.push_back( entry.second._desc );
        }
        for ( const auto& [cacheKey, weakOperation] : _mapLoading )
        {
            const shared_ptr<LoadOperation> pOperation = weakOperation.lock();
            const bool                      bListed    = pOperation == nullptr || pOperation->_desc._source.isEmpty() || ContainerUtil::contains( _mapCache, cacheKey );
            if ( bListed == false )
                outListDesc.push_back( pOperation->_desc );
        }
        for ( const auto& [cacheKey, failed] : _mapFailedLoad )
        {
            const bool bListed = failed._desc._source.isEmpty() || ContainerUtil::contains( _mapCache, cacheKey ) || ContainerUtil::contains( _mapLoading, cacheKey );
            if ( bListed == false )
                outListDesc.push_back( failed._desc );
        }
    }

    optional<string> ShaderCacheSubsystem::findCompileFailure( string_view shaderPath ) const
    {
        scoped_lock<mutex> lock{ _mutexCache };
        for ( const auto& [cacheKey, failed] : _mapFailedLoad )
        {
            if ( failed._desc._source.str() == shaderPath )
                return failed._errorMessage;
        }
        return nullopt;
    }

    bool ShaderCacheSubsystem::tryGetCachedBytecode( const ShaderCompileDesc& desc, vector<uint8>& outBytecode ) const
    {
        outBytecode.clear();
        const string                          cacheKey = makeCacheKey( desc );
        shared_ptr<const ShaderCompileResult> pResult;
        {
            scoped_lock<mutex> lock{ _mutexCache };
            const auto         iter = _mapCache.find( cacheKey );
            if ( iter == _mapCache.end() )
                return false;
            pResult = iter->second._pResult;
        }
        outBytecode = pResult->_bytecode; // 사본은 잠금 밖에서 뜬다(핫 리로드의 비교 한 번)
        return true;
    }

    bool ShaderCacheSubsystem::replaceCompiled( const ShaderCompileDesc& desc, const ShaderCompileResult& result )
    {
        if ( result._bSuccess == false || result._bytecode.empty() )
        {
            SW_LOG_ERROR_ID( "ShaderCacheSubsystem.ReplaceWithFailedResult", "Shader '%#' (%#): only a successful compile result can replace a cache entry", desc._source.c_str(), desc._entryPoint.c_str() );
            return false;
        }
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 바꿔 넣는 바이트코드 사본도 처음 읽을 때와 같은 줄에서 센다
        recordRequest( desc, result._record._key );
        Entry              entry{ desc, 0, sw::make_shared<const ShaderCompileResult>( result ) };
        string             cacheKey = makeCacheKey( desc );
        scoped_lock<mutex> lock{ _mutexCache };
        entry._replaceSerial = ++_replaceCount;
        _mapFailedLoad.erase( cacheKey );
        _mapCache.insert_or_assign( std::move( cacheKey ), std::move( entry ) );
        return true;
    }

    SW_ENGINE_SUBSYSTEM_SLOT( ShaderCacheSubsystem );
    SW_ENGINE_SUBSYSTEM( ShaderCacheSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
