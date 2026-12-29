/**
 * @file ShaderCacheSubsystem.h
 * @brief 셰이더 컴파일 결과 캐시 매니저입니다.
 * @note AssetManager 가 아닙니다. 셰이더 바이트코드는 RHI와 컴파일러의 수명을 따르며 팩 에셋 인스턴스와 분리합니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/ObserverSlot.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Diagnostics/BusyTimeAccumulator.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderRequestLog.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionLibrary.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IShaderBytecodeProvider;
    class ShaderCacheSubsystem;

    /** @brief 이전 성공 판이 없는 컴파일 실패에 사람이 고른 일입니다(`ShaderCacheSubsystem::subscribeCompileRetryDialog`). */
    ENUM()
    enum class ShaderCompileRetryAction : uint8
    {
        Retry, ///< 소스를 다시 읽어 같은 요청을 다시 컴파일한다
        Skip,  ///< 실패를 그대로 돌려준다. 이 실행에서 같은 요청은 다시 묻지 않는다
    };
    /** @brief 컴파일 실패를 묻는 창의 함수 형식입니다. 컴파일하던 스레드(로드 워커 · 로드 스레드 · 데우기 워커)에서 불린다. */
    using ShaderCompileRetryDelegate = ShaderCompileRetryAction( const ShaderCompileDesc& desc, const string& errorMessage );
    /** @brief 창 등록 토큰입니다. 토큰이 사라지면 창이 떨어지고 실패를 그대로 돌려준다. 캐시보다 먼저 사라져야 한다. */
    using ShaderCompileRetrySubscription = ObserverSlot<build::PresentInDev<ShaderCompileRetryDelegate>>::Subscription;

    /**
     * @class ShaderCompileRetryPrompt
     * @brief 컴파일 실패를 묻는 창의 칸 · 창 잠금 · 건너뛴 요청 목록입니다(`ShaderCacheSubsystem`). 창은 개발 도구만 걸어 배포는 셋 다 없다(아래 특수화).
     * @tparam TDialog 창의 함수 형식입니다. `build::PresentInDev<ShaderCompileRetryDelegate>` 로 씌운다.
     */
    template <typename TDialog>
    class ShaderCompileRetryPrompt
    {
    public:
        ShaderCompileRetryPrompt()
            : _dialog{}
            , _mutexDialog{}
            , _listSkippedKey{}
        {
        }

        /** @brief 창 @p pfnDialog 를 겁니다(`ShaderCacheSubsystem::subscribeCompileRetryDialog`). */
        [[nodiscard]] ShaderCompileRetrySubscription bind( TDialog* pfnDialog ) { return _dialog.bind( pfnDialog ); }
        /** @brief 걸린 창에 실패를 묻습니다. 창이 없거나 이 실행에서 이미 건너뛴 요청(@p cacheKey)이면 묻지 않고 `Skip` 입니다. */
        [[nodiscard]] ShaderCompileRetryAction ask( const ShaderCompileDesc& desc, const string& cacheKey, const string& errorMessage )
        {
            TDialog* const pfnDialog = _dialog.get();
            if ( pfnDialog == nullptr )
                return ShaderCompileRetryAction::Skip;
            // 잠금은 창에만 건다. 다시 컴파일하는 동안 다른 워커의 실패가 창을 띄워도 된다.
            scoped_lock<mutex> lock{ _mutexDialog };
            if ( VectorUtil::contains( _listSkippedKey, cacheKey ) )
                return ShaderCompileRetryAction::Skip;
            const ShaderCompileRetryAction action = pfnDialog( desc, errorMessage );
            if ( action == ShaderCompileRetryAction::Skip )
                _listSkippedKey.push_back( cacheKey );
            return action;
        }

    private:
        ObserverSlot<TDialog>          _dialog;                       ///< 로드 워커가 잠금 없이 읽는다
        mutex                          _mutexDialog;                  ///< 창을 한 번에 하나만 띄운다(데우기 워커 여럿이 함께 질 수 있다)
        vector<string> _listSkippedKey SW_GUARDED_BY( _mutexDialog ); ///< 건너뛴 요청의 캐시 키 — 데우기 뒤 PSO 생성이 같은 요청을 다시 내도 또 묻지 않는다
    };

    /** @brief 배포의 창 자리입니다. 저장이 없고 실패를 그대로 돌려줍니다. */
    template <typename TDialog>
    class ShaderCompileRetryPrompt<build::AbsentInShipping<TDialog>>
    {
    public:
        [[nodiscard]] ShaderCompileRetrySubscription  bind( TDialog* ) noexcept { return {}; }
        [[nodiscard]] static ShaderCompileRetryAction ask( const ShaderCompileDesc&, const string&, const string& ) noexcept { return ShaderCompileRetryAction::Skip; }
    };

    /**
     * @brief 컴파일 결과 디스크 캐시 매니저입니다.
     * @details 엔진에서는 서브시스템 `ShaderCacheSubsystem`(모든 호스트)입니다. 서버는 빈 캐시만 만듭니다(씬 쿠킹의 Headless 가 의존합니다).
     */
    REFLECT( DevReflect )
    class SW_API ShaderCacheSubsystem : public Subsystem
    {
    public:
        /**
         * @class LoadOperation
         * @brief 셰이더 바이트코드 하나를 얻는 로드의 공유 상태입니다. 쿠킹본 정책은 팩의 쿠킹본, 소스 정책은 컴파일이며 셰이더 DDC 를 먼저 본다(`ShaderCacheSubsystem::loadOrCompile`).
         * @details 결과는 실패해도 남긴다(`getResult`, 컴파일 오류 문구). 로드 작업은 캐시를 원시 포인터로 가리키므로 캐시 종료(`shutdown`)가 진행 중인 로드를 모두 기다린다.
         */
        class SW_API LoadOperation final : public AssetLoadOperation
        {
        public:
            using AssetType = const ShaderCompileResult;

            LoadOperation( ShaderCacheSubsystem* pCache, const ShaderCompileDesc& desc, string cacheKey, uint64 replaceCountAtStart );

            /** @brief 바이트코드입니다. `Ready` 일 때만 쓸 수 있습니다(`AssetHandle::get` 이 상태를 본다). */
            const shared_ptr<const ShaderCompileResult>& getAsset() const { return _pResult; }
            /** @brief 끝난 로드의 결과입니다. 실패해도 오류 문구가 들어 있습니다. 끝나기 전에는 nullptr 입니다. */
            const shared_ptr<const ShaderCompileResult>& getResult() const { return _pResult; }

        protected:
            [[nodiscard]] expected<void> runLoad() override;

        private:
            friend class ShaderCacheSubsystem;

            ShaderCacheSubsystem*                 _pCache;
            ShaderCompileDesc                     _desc;
            string                                _cacheKey;
            uint64                                _replaceCountAtStart; ///< 넣을 때의 `ShaderCacheSubsystem::_replaceCount` — 그 뒤에 바뀐 항목은 이 로드보다 새것이다
            shared_ptr<const ShaderCompileResult> _pResult;
        };

        /** @brief 셰이더 로드 핸들입니다(`ShaderCacheSubsystem::request`). */
        using Handle = AssetHandle<LoadOperation>;

        REFLECT_BODY( DevReflect );

        /** @brief 서브시스템 이름입니다(다른 선언의 의존 항목이 이 상수를 가리킵니다). */
        SW_SUBSYSTEM_NAME( "ShaderCacheSubsystem", MemoryTag::Shader );
        ShaderCacheSubsystem();
        ~ShaderCacheSubsystem() override;

        ShaderCacheSubsystem( const ShaderCacheSubsystem& )            = delete;
        ShaderCacheSubsystem& operator=( const ShaderCacheSubsystem& ) = delete;

        // Subsystem: 기동 단계 `ShaderCacheSubsystem`.
        SubsystemInitResult initializeSubsystem() override { return initialize() ? SubsystemInitResult::Succeeded : SubsystemInitResult::Failed; }
        void                shutdownSubsystem() override { shutdown(); }

        SubsystemHostMask getSubsystemHost() const override { return SubsystemHostMask::All; }
        /** @brief 에셋 매니저 뒤에 섭니다 — 바이트코드 공급자를 고르는 콘텐츠 정책을 그것이 정한다. */
        span<const utf8* const> getSubsystemDependencies() const override;

        /**
         * @brief 바이트코드 로드를 요청합니다. 같은 요청(경로 · 진입점 · 스테이지 · 대상 · 코드젠 · define)을 읽는 중이면 그 로드를 받고, 아니면 워커가 읽거나
         *        컴파일합니다(엔진 태스크가 없으면 이 자리에서). PSO 를 만들기 전에 미리 데워 둘 때 씁니다.
         */
        Handle request( const ShaderCompileDesc& desc );
        /**
         * @brief 캐시에 있으면 반환하고, 없거나 소스가 바뀌었으면 컴파일한 뒤 캐시합니다. 메모리 적중은 로드 작업 없이 이 자리에서 답하고, 아니면 `request` 와 같은 로드 작업을 기다립니다(새 로드는 이 자리에서).
         * @return 캐시가 든 한 벌입니다(늘 있다, 실패하면 오류 글을 담은 결과). 바이트를 가져가야 하는 쪽만 사본을 뜬다.
         */
        shared_ptr<const ShaderCompileResult> getOrCompile( const ShaderCompileDesc& desc );
        /**
         * @brief 요청 @p desc 의 바인딩 리플렉션을 구합니다. 쿠킹본 정책은 쿠킹된 매니페스트, 소스 정책은 이 캐시가 얻은 바이트코드에서 만든다(공급자가 정한다).
         * @details 매니페스트와 바이트코드는 같은 출처여야 한다 — 섞으면 레이아웃과 바이트코드가 어긋난다. 머티리얼 스키마와 바인딩 레이아웃이 이 하나로 구한다.
         *          공급자가 든 한 벌을 나눠 준다(복사하지 않는다). 못 구하면 nullptr 입니다.
         */
        [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( const ShaderCompileDesc& desc );
        /** @brief 컴파일 캐시를 비웁니다. */
        void clearCache();

        /**
         * @brief 지금까지 컴파일한 셰이더들의 요청을 모읍니다.
         * @details "이 실행에서 실제로 쓰이는 셰이더"의 기준이 여기입니다. 수동 리로드는 따로 등록 목록을
         *          두지 않고 이것을 씁니다(따로 채우는 목록은 채우는 쪽을 빠뜨리면 리로드 단축키가 빈 목록을 돕니다).
         *          컴파일 중인 요청도 든다 — 편집 앞의 소스를 읽은 컴파일이 편집 뒤에 끝나면 옛 바이트코드가 캐시에 남는다. 목록에 들어야 다시 컴파일해 견준다.
         *          한 번도 성공하지 못한 요청도 든다 — 빠지면 처음부터 틀린 셰이더는 고친 뒤 리로드해도 그려지지 않는다(언리얼 `RecompileShaders` 는 진 것도 다시 컴파일한다).
         */
        void collectCompiledDescs( vector<ShaderCompileDesc>& outListDesc ) const;
        /** @brief 셰이더 @p shaderPath 가 성공 판 없이 진 요청이 있으면 그 컴파일러 글입니다(머티리얼 그래프 창의 상태 줄). */
        [[nodiscard]] optional<string> findCompileFailure( string_view shaderPath ) const;

        /**
         * @brief 메모리 캐시에 든 이 요청의 바이트코드를 @p outBytecode 에 담습니다. 없으면 false 입니다.
         * @details 재컴파일(`ShaderRecompiler`)이 "바이트가 바뀌었나" 를 이것과 견준다 — 바뀌지 않은 셰이더의 PSO 를 다시 만들지 않는다.
         */
        [[nodiscard]] bool tryGetCachedBytecode( const ShaderCompileDesc& desc, vector<uint8>& outBytecode ) const;
        /**
         * @brief 재컴파일(`ShaderRecompiler`)이 새로 낸 바이트코드로 이 요청의 항목 하나만 바꿉니다. 성공한 결과가 아니면 오류를 남기고 false 입니다.
         * @details 캐시를 통째로 비우지 않는다 — 비우면 이번 묶음에서 컴파일이 깨진 셰이더의 마지막 성공 판까지 사라져 다음 요청이 깨진 소스를 다시 컴파일하다 진다.
         *          언리얼은 재컴파일이 실패한 셰이더의 이전 셰이더 맵을 그대로 쓴다 — 같은 규칙이다.
         *          이 앞에 시작한 로드는 옛 소스를 읽었을 수 있다 — 그 로드는 이 항목을 덮지 않고 이 항목을 답으로 돌려준다.
         */
        [[nodiscard]] bool replaceCompiled( const ShaderCompileDesc& desc, const ShaderCompileResult& result );
        /**
         * @brief 실시간 컴파일이 실제로 쓰는 요청입니다. @p bDebugCodegen 이 켜졌으면 디버그 코드젠(RenderDoc 에서 한 줄씩), 아니면 요청 그대로(쿠킹과 같은 최적화)입니다.
         * @details 캐시의 실시간 컴파일과 `ShaderRecompiler` 의 재컴파일이 이 하나로 코드젠을 정합니다. 깃발은 둘 다 `isRuntimeDebugCodegen` 의 값을 넘긴다.
         *          둘이 따로 정하면 DDC 에 두 코드젠이 섞이고, 핫 리로드한 셰이더만 디버그 정보를 잃습니다.
         *          쿠킹된 바이너리는 이 규칙을 타지 않습니다(쿠커는 늘 최적화 코드젠).
         */
        [[nodiscard]] static ShaderCompileDesc makeLiveCompileDesc( const ShaderCompileDesc& desc, bool bDebugCodegen );
        /**
         * @brief 실시간 컴파일의 디버그 코드젠 깃발입니다. 진단 정책(`RenderDiagnosticsPolicy::_bShaderDebugCodegen`)을 기동(`initialize`, 기동 스레드)에서 한 번 뜬 값이다.
         * @details 진단 정책의 채우는 쪽은 개발 변수(`gv_shaderDebugCodegen`)를 읽는다 — 컴파일 워커가 그것을 직접 읽으면 콘솔 쓰기와 겹친다. 기동 때 컴파일한 셰이더도 따라야 해
         *          명령줄로 주는 값이라 실행 중 바꿀 일이 없다 — 공급자(`RuntimeShaderBytecodeProvider`)가 만들 때 사본을 든다.
         */
        [[nodiscard]] bool isRuntimeDebugCodegen() const { return _bLiveDebugCodegen != SW_FALSE; }

        /**
         * @brief 요청에 싣는 엔진 설정 사본입니다(`initialize` 와 설정 다시 읽기 알림이 뜬다). 엔진 없이 공급자만 건 캐시(`initializeWithProvider` — 테스트)는 비어 있다.
         * @details 캐시를 거치지 않고 컴파일하는 쪽(`ShaderRecompiler`)이 요청에 이것을 싣는다. 아무 스레드에서 불러도 된다(잠근다).
         */
        [[nodiscard]] optional<ShaderEnginePolicy> findEnginePolicy() const;
        /**
         * @brief 컴파일(셰이더 공급자 로드인 팩 읽기 · 컴파일, 그리고 RHI 의 파이프라인 생성인 드라이버 링크 · 특수화)이 하나라도 진행 중이던 벽시계 시간입니다(겹친 일은 한 번).
         * @details 자동화의 모든 벽시계 시한(전체 · `WaitUntil timeoutWall`)과 행 감시가 이만큼을 뺀다 — 빈 캐시의 첫 실행이 컴파일하는 동안 시한에 지지 않게.
         *          파이프라인 생성은 `IRHIDevice::createPipelineState` 한 입구가 센다(GL 은 링크가 프레임 하나에 수십 초 걸렸다). 시계가 스스로 잠근다.
         */
        [[nodiscard]] BusyTimeAccumulator& getCompileBusyTimeAccumulator() { return _compileBusy; }

        /** @brief 읽은 리플렉션 매니페스트입니다. `ShaderReflectionLibrary` 의 조회 · 비우기가 서브시스템 칸으로 찾아 씁니다. */
        ShaderReflectionManifestCache& getReflectionManifests() { return _reflectionManifests; }

        /**
         * @brief 사용자가 고친 셰이더를 컴파일할 증표입니다(에디터의 다시 읽기 · 셰이더 재컴파일). 자동화 실행이 컴파일을 막았으면 nullptr 입니다.
         * @details 실행 중 컴파일하는 쪽은 이것으로만 증표를 얻는다. 화면을 그리다 만난 캐시 미스는 받지 못해 오류가 된다(`ShaderNotBaked`).
         */
        [[nodiscard]] const ShaderCompileKey* findEditCompileKey() const;
        /** @brief 고친 셰이더의 컴파일을 켜고 끕니다. 시나리오 실행기가 시나리오의 선언(`compilesShaders`)대로 정한다. 기본은 켜짐이다. */
        void setEditCompileAllowed( bool bAllowed ) { _bEditCompileAllowed.store( bAllowed ? SW_TRUE : SW_FALSE, std::memory_order_relaxed ); }
        /** @brief 소스 @p source 를 고친 것으로 적습니다. 그 소스의 새 변형은 이 실행에서 컴파일한다(머티리얼을 다시 읽으면 define 조합이 바뀐다). */
        void allowCompile( const ShaderCompileKey& key, const ShaderSourceID& source );

        /**
         * @brief 이전 성공 판이 없는 컴파일 실패(기동 · 처음 요청)를 사람에게 묻는 창 @p pfnDialog 를 겁니다. 칸은 하나라 이미 걸려 있으면 단언하고 빈 토큰입니다.
         * @details 개발 도구가 사람이 지켜보는 에디터 실행에서만 건다. 무인 실행 · 테스트는 걸지 않아 실패를 그대로 받는다. 마지막 성공 판이 있는 실패(핫 리로드 · 편집하다 깨진 소스)는
         *          묻지 않고 그 판으로 그린다. 창은 한 번에 하나만 뜬다. 언리얼 `r.ShaderDevelopmentMode` 의 글로벌 셰이더 컴파일 오류 "Retry" 창 자리다.
         */
        [[nodiscard]] ShaderCompileRetrySubscription subscribeCompileRetryDialog( ShaderCompileRetryDelegate* pfnDialog ) { return _compileRetryPrompt.bind( pfnDialog ); }

    private:
        /// @brief 인메모리 캐시 한 항목입니다(컴파일 요청 + 바이트코드 + 소스 지문).
        struct Entry
        {
            /** @brief 이 항목을 만든 컴파일 요청. 수동 리로드가 이것으로 다시 컴파일합니다. */
            ShaderCompileDesc _desc;
            uint64            _replaceSerial{ 0 }; ///< 재컴파일이 이 항목을 바꾼 번호입니다(`ShaderCacheSubsystem::replaceCompiled`). 로드가 넣은 항목은 0.
            /**
             * @brief 컴파일 결과입니다(늘 있다). 지금도 맞는지는 공급자가 본다(`IShaderBytecodeProvider::isCurrent` — 실행 중 컴파일은 결과의 쿠킹 기록으로).
             * @details 한 벌을 메모리 적중 · 로드 작업 · 부른 쪽이 함께 든다. 값으로 들면 적중마다 바이트코드를 세 번 베꼈다(항목 꺼내기 · 로드 작업 · 반환).
             */
            shared_ptr<const ShaderCompileResult> _pResult;
        };

        /** @brief 성공 판 없이 진 요청 한 항목입니다. 수동 리로드가 다시 컴파일하고, 에디터가 오류 글을 보여 줍니다. */
        struct FailedLoad
        {
            ShaderCompileDesc _desc;
            string            _errorMessage;
        };

        /**
         * @brief 셰이더 캐시를 초기화합니다. 바이트코드 공급자는 콘텐츠 정책(쿠킹본 · 소스)으로 고릅니다.
         * @details 엔진 설정 중 셰이더에 들어가는 값의 사본(`ShaderEnginePolicy`)을 뜨고, 설정 다시 읽기 알림(게임 스레드)마다 다시 뜬다 — 요청이 그 사본을 싣고 워커로 간다.
         */
        [[nodiscard]] bool initialize();
        /** @brief 셰이더 캐시를 정리하고 종료합니다. 리플렉션 매니페스트 캐시(`ShaderReflectionLibrary`)도 비웁니다. */
        void shutdown();
        /**
         * @brief 공급자 @p pProvider 를 걸고 캐시를 초기화합니다. `initialize` 가 정책으로 고른 공급자를 이것으로 겁니다.
         * @details 테스트가 디스크 · 팩 없이 공급자 규칙(쿠킹본의 상수 지문 등)만 시험할 때 바로 부른다. 비어 있으면 오류로 false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool initializeWithProvider( unique_ptr<IShaderBytecodeProvider>&& pProvider );

    private:
        /** @brief 디스크를 읽지 않는 스레드의 요청을 대신 도는 로드 스레드입니다. 완전한 타입은 cpp 에만 있습니다. */
        struct LoadThread;

        /**
         * @brief @p body 를 로드 스레드에서 돌리고 끝날 때까지 기다립니다 — 디스크 IO 가 금지된 스레드(`ScopedDisallowDiskIO`)의 동기 요청이다.
         * @details 태스크로 내지 않는다: 기다리는 동안 다른 태스크를 도우면 렌더 스레드가 잠금을 쥔 채 남의 일을 돌 수 있고, 워커가 모두 찬 프레임에는 로드가 뒤로 밀린다.
         */
        void runOnLoadThread( const Delegate<void()>& body );
        /** @brief 인메모리 캐시의 키입니다(경로 · 진입점 · 스테이지 · 대상 · 코드젠 · define). */
        static string makeCacheKey( const ShaderCompileDesc& desc );
        /** @brief `request` 와 `getOrCompile` 의 본문입니다. 새 로드를 @p placement 에서 시작합니다(`TaskExecutionThread`). */
        Handle requestWith( const ShaderCompileDesc& desc, TaskExecutionThread placement );
        /**
         * @brief @p desc 에 엔진 설정 사본(`_enginePolicy`)을 실은 사본입니다. 로드 작업과 메모리 적중 판정이 같은 설정으로 본다.
         * @details 요청이 실어 온 값은 덮는다. 메모리 키에는 설정이 없어(`makeCacheKey`) 한 키가 두 설정을 보면 적중이 모두 낡음으로 판정돼 항목이 매번 다시 로드된다 — 주인은 이 캐시 하나다.
         */
        ShaderCompileDesc makeLoadDescLocked( const ShaderCompileDesc& desc ) const SW_REQUIRES_LOCK( _mutexCache );
        /**
         * @brief 메모리 캐시의 @p cached 가 요청 @p desc 에도 맞는지 공급자에게 묻고(`IShaderBytecodeProvider::isCurrent`, 구간 `Shader.memoryHitCheck`) 맞으면 적중으로 셉니다.
         * @details `getOrCompile` 의 앞 판정과 로드 단계(`loadOrCompile`)가 같은 판정 · 계수를 쓴다. 파일을 볼 수 있어 잠금 밖에서 부른다.
         */
        [[nodiscard]] bool takeMemoryHit( const ShaderCompileResult& cached, const ShaderCompileDesc& desc );
        /** @brief 로드 단계 본문입니다 — 인메모리 캐시 다음, 쿠킹본 정책은 팩의 쿠킹본만, 소스 정책은 컴파일(셰이더 DDC 를 먼저 본다)입니다(이 스레드). */
        shared_ptr<const ShaderCompileResult> loadOrCompile( const ShaderCompileDesc& desc, const string& cacheKey, uint64 replaceCountAtStart );
        /** @brief 실패 @p failed 를 걸린 창에 묻고, 다시 컴파일을 고를 때마다 @p provider 로 다시 얻습니다. 창이 없거나 건너뛰면 마지막 실패를 돌려준다. */
        ShaderCompileResult retryFailedCompile( const IShaderBytecodeProvider& provider, const ShaderCompileDesc& desc, const string& cacheKey, ShaderCompileResult failed );
        /** @brief 기동 때 고른 공급자입니다. 초기화 전에 부르면 멈춘다. */
        const IShaderBytecodeProvider& getProvider() const;
        /** @brief 진행 중인 로드를 모두 기다립니다(종료 — 워커의 로드가 사라진 캐시에 쓰지 않게). 테스트가 공급자를 바꾸기 전에 개발 메서드로 부른다. */
        FUNCTION( TestCallable )
        void waitForLoadsInFlight();
        /** @brief 설정 다시 읽기 알림입니다(게임 스레드). 엔진 설정이면 요청에 실을 사본을 다시 뜬다. */
        void onConfigReloaded( const hashed_string& configTypeName );
        /**
         * @brief 처음 만난 요청 @p desc 를 이 실행의 기록 파일(`ShaderRequestLog::getFolderPath`)에 덧붙입니다. 다시 풀 수 없는 소스(작업 도메인)와 쿠킹본 정책은 적지 않는다.
         * @details 만난 자리에서 바로 쓴다. 굽지 않은 엔진 패스는 치명적 오류로 이어져 종료 때 쓰면 그 요청이 남지 않는다. 스스로 잠근다(`_mutexCache` 밖에서 부른다).
         */
        void recordRequest( const ShaderCompileDesc& desc, uint64 dependencyKey );
        /** @brief 소스 @p source 를 실행 중에 컴파일해도 되면 증표이고 아니면 nullptr 입니다 — 작업 도메인 · 고친 소스(`allowCompile`) · 디버그 코드젠만이다. */
        [[nodiscard]] const ShaderCompileKey* findCompileKeyFor( const ShaderSourceID& source ) const;

    private:
        PROPERTY( NoSave )                                                               ///< 테스트가 공급자를 잠시 가짜로 바꾼다(`ScopedFakeShaderBytecode.h`, 개발 구성 칸)
        unique_ptr<IShaderBytecodeProvider>                        _pProvider;           ///< 기동 때(`initialize`) 콘텐츠 정책으로 고른 바이트코드 공급자. 로드 워커는 읽기만 한다
        ShaderReflectionManifestCache                              _reflectionManifests; ///< 읽은 리플렉션 매니페스트(`ShaderReflectionLibrary` 의 조회가 찾는다)
        unordered_map<string, Entry> _mapCache                     SW_GUARDED_BY( _mutexCache );
        unordered_map<string, weak_ptr<LoadOperation>> _mapLoading SW_GUARDED_BY( _mutexCache ); ///< 읽거나 컴파일 중인 로드(같은 요청은 같은 로드 작업). `_mutexCache` 로 지킨다
        unordered_map<string, FailedLoad> _mapFailedLoad           SW_GUARDED_BY( _mutexCache ); ///< 성공 판 없이 진 요청 — 캐시 항목이 없어도 수동 리로드가 다시 컴파일한다(`collectCompiledDescs`)
        mutable mutex                                              _mutexCache;
        optional<ShaderEnginePolicy> _enginePolicy                 SW_GUARDED_BY( _mutexCache );      ///< 요청에 싣는 엔진 설정 사본(`findEnginePolicy`) — 워커가 설정을 직접 읽지 않게 요청을 받는 자리에서 싣는다
        uint64 _replaceCount                                       SW_GUARDED_BY( _mutexCache );      ///< `replaceCompiled` 수. 로드가 시작할 때의 값보다 뒤에 바뀐 항목을 가린다
        mutex                                                      _mutexRequestLog;                  ///< 기록과 기록 파일을 지킨다. 파일을 쓰므로 `_mutexCache` 와 나눈다
        ShaderRequestLog _requestLog                               SW_GUARDED_BY( _mutexRequestLog ); ///< 굽지 않아 졌거나 편집하며 컴파일한 요청(백엔드 교체로 메모리 캐시를 비워도 남는다)
        AbsolutePath _requestLogPath                               SW_GUARDED_BY( _mutexRequestLog ); ///< 이 실행의 기록 파일. 첫 요청을 적을 때 정한다
        unordered_set<string> _setEditedSource                     SW_GUARDED_BY( _mutexCache );      ///< 사용자가 고쳐 다시 읽은 소스(`allowCompile`). 이 소스의 요청만 컴파일한다
        Subscription                                               _configReloadedSubscription;       ///< 설정 다시 읽기 알림 구독(`onConfigReloaded`)
        PROPERTY( NoSave )
        DevCounter _memoryHitCount; ///< `getMemoryHitCount` — 로드 워커가 함께 센다
        PROPERTY( NoSave )
        DevCounter                                                                _providerLoadCount;   ///< `getProviderLoadCount` — 로드 워커가 함께 센다
        BusyTimeAccumulator                                                       _compileBusy;         ///< `getCompileBusyTimeAccumulator` — 로드 워커 · PSO 워커가 함께 센다
        ShaderCompileRetryPrompt<build::PresentInDev<ShaderCompileRetryDelegate>> _compileRetryPrompt;  ///< `subscribeCompileRetryDialog` 의 창
        unique_ptr<LoadThread>                                                    _pLoadThread;         ///< `runOnLoadThread` 의 스레드 — 처음 쓸 때 띄우고 `shutdown` 이 합류한다
        atomic<uint8>                                                             _bEditCompileAllowed; ///< `setEditCompileAllowed` — 로드 워커가 읽는다
        uint8                                                                     _bLiveDebugCodegen;   ///< `isRuntimeDebugCodegen` — 기동에서만 쓴다(그때는 로드가 없다)
        uint8                                                                     _bRecordsRequests;    ///< 소스 정책이라 요청을 적는다 — 기동에서만 쓴다

        SW_SUBSYSTEM_SLOT( ShaderCacheSubsystem, Required, GameVisible );
    };
} // namespace sw
