/**
 * @file ShaderRecompiler.h
 * @brief 이 실행에서 컴파일된 셰이더를 요청이 있을 때 다시 컴파일합니다(수동 리로드).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RHIPipelineStateDesc;

    /** @brief 재컴파일 묶음 하나에서 바이트코드가 바뀐 셰이더 경로들입니다. 컴파일 · 리플렉션 캐시를 비운 뒤에 한 번 불린다. */
    using ShaderRecompiledDelegate = Delegate<void( const vector<string>& listShaderPath )>;

    /**
     * @class ShaderRecompiler
     * @brief 이 실행에서 컴파일된 셰이더를 요청이 있을 때 다시 컴파일합니다.
     * @details `queueReloadAll` 이 큐를 채우고 `update` 가 실제로 컴파일합니다. 트리거는 디버그 액션
     *          `ReloadShaders`(Ctrl+F8)입니다. 큐를 채울 때 `ShaderCacheSubsystem` 가 가지고 있는 목록을 씁니다.
     *          이 실행에서 실제로 컴파일된 셰이더가 곧 리로드 대상이기 때문입니다(따로 채우는 등록 목록을 두면 채우는 쪽을
     *          빠뜨렸을 때 단축키가 빈 목록을 돕니다).
     *          `.hlsl` 파일 감시로 자동 재컴파일하는 경로는 두지 않습니다.
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API ShaderRecompiler
    {
    public:
        /**
         * @brief 리로드가 진 셰이더 파일 하나입니다. 그 파일은 마지막으로 만들어진 판으로 그린다.
         * @details 지는 자리는 둘이다 — 컴파일(묶음 안, `ShaderCacheSubsystem::replaceCompiled` 를 하지 않았다)과 PSO 생성(묶음 뒤 렌더 스레드, 리로드 앞의 PSO 로 되돌렸다 — `_listPipelineShader`).
         */
        struct ReloadFailure
        {
            string _path;         ///< 셰이더 소스 경로. 되돌린 PSO 면 그 PSO 의 셰이더 하나다(픽셀 → 컴퓨트 → 정점 — 가장 자주 고치는 스테이지)
            string _errorMessage; ///< 그 파일에서 처음 진 변형의 컴파일러 오류 글. 되돌린 PSO 면 어느 패스 · 쓰임의 PSO 인지다
            /// 되돌린 PSO 가 쓰는 셰이더 경로들입니다(`reportPipelineKept`). 비어 있으면 컴파일이 진 줄이다. 이 가운데 하나의 바이트코드가 바뀌는 묶음이 그 PSO 를 다시 만들어 보므로 줄을 지운다.
            vector<string> _listPipelineShader{};
        };

        REFLECT_BODY( DevReflect );
        /** @brief 빈 대기 큐로 시작합니다. */
        ShaderRecompiler();
        /** @brief shutdown 을 불러 대기 큐를 비웁니다. */
        ~ShaderRecompiler();

        /** @brief 복사를 금지합니다. */
        ShaderRecompiler( const ShaderRecompiler& ) = delete;
        /** @brief 대입을 금지합니다. */
        ShaderRecompiler& operator=( const ShaderRecompiler& ) = delete;
        /** @brief 이동을 금지합니다. */
        ShaderRecompiler( ShaderRecompiler&& ) = delete;
        /** @brief 이동 대입을 금지합니다. */
        ShaderRecompiler& operator=( ShaderRecompiler&& ) = delete;

        /** @brief 재컴파일을 받는 상태로 둡니다(`shutdown` 뒤 백엔드가 다시 서면 다시 부른다). */
        void initialize();

        /** @brief 어떤 셰이더든 다시 컴파일되면 부르는 콜백을 겁니다(PSO 바인딩 레이아웃 무효화용). 칸 주인은 하나다(이미 걸려 있으면 단언). */
        void registerAnyShaderRecompiled( ShaderRecompiledDelegate onAnyRecompiled )
        {
            SW_ASSERT( _onAnyRecompiled.isBound() == false );
            _onAnyRecompiled = std::move( onAnyRecompiled );
        }
        /** @brief 재컴파일 콜백 칸을 비웁니다. 건 쪽이 내려갈 때 부른다. */
        void unregisterAnyShaderRecompiled() { _onAnyRecompiled = {}; }

        /** @brief 대기 중인 리로드 목록을 꺼내 다시 컴파일합니다. */
        void update();

        /** @brief 대기 큐를 비우고 초기화 표시를 해제합니다. */
        void shutdown();

        /**
         * @brief 이 실행에서 컴파일된 셰이더를 모두 리로드 큐에 넣습니다.
         * @details 대상 목록은 `ShaderCacheSubsystem::collectCompiledDescs` 에서 가져옵니다. 별도 등록 목록을 두지
         *          않는 이유는 클래스 주석을 참고하십시오.
         */
        void queueReloadAll();

        /** @brief 끝난 재컴파일 묶음(`update` 가 대기 목록을 비운 번) 수입니다. 시나리오가 단축키 뒤 묶음이 끝났는지 본다(`Shader.RecompilePassCount`). */
        uint32 getCompletedPassCount() const { return _completedPassCount.load( std::memory_order_acquire ); }
        /**
         * @brief 지금 진 채인 셰이더 파일들의 복사본입니다(파일마다 하나). 묶음은 이 실행에서 컴파일한 셰이더를 모두 돌므로 목록에 없는 파일은 지금 맞다.
         * @details 에디터가 목록 번호(`getFailureSerial`)가 바뀔 때 읽어 알림을 띄우고 닫는다. 되돌린 PSO 의 줄은 그 PSO 의 셰이더 하나의 바이트코드가 다시 바뀌는 묶음까지 남는다 —
         *          바이트가 그대로면 PSO 를 다시 만들어 보지 않아 되돌린 채이기 때문이다.
         */
        [[nodiscard]] vector<ReloadFailure> copyLastFailures() const;
        /** @brief 실패 목록(`copyLastFailures`)이 바뀔 때마다 오르는 번호입니다 — 묶음 끝과, 묶음 뒤에 온 되돌림 알림(`reportPipelineKept`). */
        uint32 getFailureSerial() const { return _failureSerial.load( std::memory_order_acquire ); }
        /**
         * @brief 컴파일은 됐지만 다시 만들지 못해 리로드 앞의 PSO 로 되돌린 PSO @p desc 를 실패 목록에 더합니다. 어느 스레드에서나 부른다(렌더 스레드가 묶음 뒤에 알린다).
         * @param label 되돌린 PSO 의 패스 · 쓰임 이름입니다(알림 글에 싣는다).
         * @details 같은 파일은 한 줄이다. 컴파일이 진 줄이 이미 있으면 그대로 두고(컴파일러 오류가 더 가깝다), 되돌린 줄이 이미 있으면 이 PSO 의 셰이더만 그 줄에 보탠다.
         */
        void reportPipelineKept( const RHIPipelineStateDesc& desc, string_view label );

    private:
        /**
         * @brief 되돌린 PSO 의 줄 가운데 셰이더가 @p listChangedPath 에 든 것을 @p inoutListFailure 에서 지웁니다(경로는 `ShaderBindingLayoutCache::matchesShaderPath` 로 견준다).
         * @details 묶음이 렌더러에 알리기 전에 부른다 — 렌더 스레드가 그 PSO 를 다시 만들어 보고 또 지면 다시 알리는데, 그 알림은 묶음이 끝나기 전에도 온다(뒤에 지우면 새 줄을 지운다).
         */
        FUNCTION( TestCallable )
        static void removeRetriedPipelines( vector<ReloadFailure>& inoutListFailure, const vector<string>& listChangedPath );
        /**
         * @brief 묶음 끝의 실패 목록입니다 — 이번 묶음의 컴파일 오류 @p listCompileFailure 에, 앞 목록 @p listPrevious 의 되돌린 PSO 줄을 잇는다. 앞 목록의 컴파일 오류 줄은 버린다(묶음이 모두 다시 컴파일했다).
         * @details 같은 파일의 컴파일 오류가 있는 되돌린 줄은 뺀다(알림은 파일마다 하나다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static vector<ReloadFailure> mergeBatchFailures( vector<ReloadFailure> listCompileFailure, vector<ReloadFailure> listPrevious );

    private:
        mutable spin_lock                            _mutex;
        vector<ShaderCompileDesc> _listPendingReload SW_GUARDED_BY( _mutex );
        vector<ReloadFailure> _listLastFailure       SW_GUARDED_BY( _mutex ); ///< `copyLastFailures` — 묶음 끝마다 통째로 바꾼다
        ShaderRecompiledDelegate                     _onAnyRecompiled;
        atomic<bool>                                 _bInitialized{ SW_FALSE }; ///< 시작 · 종료가 쓰고 update 가 잠금 없이 읽는다 — 원자값
        atomic<uint32>                               _completedPassCount{ 0 };  ///< 게임 스레드의 `update` 가 올리고 감시 값이 읽는다
        atomic<uint32>                               _failureSerial{ 0 };       ///< `getFailureSerial` — `_listLastFailure` 를 바꾼 뒤에 올린다
    };
} // namespace sw
