/**
 * @file ShaderRecompiler.h
 * @brief 이 실행에서 컴파일된 셰이더를 요청이 있을 때 다시 컴파일합니다(수동 리로드).
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/DelegateSlot.h"

#include "Dev/Tools/DevToolsAPI.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"

namespace sw
{
    /** @brief 재컴파일 묶음 하나에서 바이트코드가 바뀐 셰이더 경로들입니다. 컴파일 · 리플렉션 캐시를 비운 뒤에 한 번 불린다. */
    using ShaderRecompiledDelegate = Delegate<void( const vector<string>& listShaderPath )>;

    /** @brief 마지막 재컴파일 묶음에서 진 셰이더 파일 하나입니다. 그 파일은 마지막 성공 판으로 그린다(`ShaderCacheSubsystem::replaceCompiled` 를 하지 않았다). */
    struct ShaderReloadFailure
    {
        string _path;         ///< 셰이더 소스 경로
        string _errorMessage; ///< 그 파일에서 처음 진 변형의 컴파일러 오류 글
    };

    /**
     * @class ShaderRecompiler
     * @brief 이 실행에서 컴파일된 셰이더를 요청이 있을 때 다시 컴파일합니다.
     * @details `triggerReloadAll` 이 큐를 채우고 `update` 가 실제로 컴파일합니다. 트리거는 디버그 액션
     *          `ReloadShaders`(Ctrl+F8)입니다. 큐를 채울 때 `ShaderCacheSubsystem` 가 가지고 있는 목록을 씁니다.
     *          이 실행에서 실제로 컴파일된 셰이더가 곧 리로드 대상이기 때문입니다(따로 채우는 등록 목록을 두면 채우는 쪽을
     *          빠뜨렸을 때 단축키가 빈 목록을 돕니다).
     *          `.hlsl` 파일 감시로 자동 재컴파일하는 경로는 두지 않습니다.
     */
    class SW_DEV_TOOLS_API ShaderRecompiler
    {
    public:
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

        /** @brief 라벨을 기억하고 초기화된 것으로 표시합니다. */
        [[nodiscard]] bool initialize( string_view label = "Shaders" );

        /** @brief 어떤 셰이더든 다시 컴파일되면 부르는 콜백을 겁니다(PSO 바인딩 레이아웃 무효화용). 칸 주인은 하나다(이미 걸려 있으면 단언) — 구독이 풀리면 빈다. */
        [[nodiscard]] Subscription registerOnAnyShaderRecompiled( ShaderRecompiledDelegate onAnyRecompiled ) { return _onAnyRecompiled.bind( std::move( onAnyRecompiled ) ); }

        /** @brief 대기 중인 리로드 목록을 꺼내 다시 컴파일합니다. */
        void update();

        /** @brief 대기 큐를 비우고 초기화 표시를 해제합니다. */
        void shutdown();

        /**
         * @brief 이 실행에서 컴파일된 셰이더를 모두 리로드 큐에 넣습니다.
         * @details 대상 목록은 `ShaderCacheSubsystem::collectCompiledDescs` 에서 가져옵니다. 별도 등록 목록을 두지
         *          않는 이유는 클래스 주석을 참고하십시오.
         */
        void triggerReloadAll();

        /** @brief 끝난 재컴파일 묶음(`update` 가 대기 목록을 비운 번) 수입니다. 시나리오가 단축키 뒤 묶음이 끝났는지 본다(`Shader.RecompilePassCount`). */
        uint32 getCompletedPassCount() const { return _completedPassCount.load( std::memory_order_acquire ); }
        /**
         * @brief 마지막 묶음에서 진 셰이더 파일들의 복사본입니다(파일마다 하나). 묶음은 이 실행에서 컴파일한 셰이더를 모두 돌므로 목록에 없는 파일은 지금 맞다.
         * @details 에디터가 묶음 수(`getCompletedPassCount`)가 바뀔 때 읽어 알림을 띄우고 닫는다.
         */
        [[nodiscard]] vector<ShaderReloadFailure> copyLastFailures() const;

    private:
        mutable shared_mutex                         _mutex;
        vector<ShaderCompileDesc> _listPendingReload SW_GUARDED_BY( _mutex );
        vector<ShaderReloadFailure> _listLastFailure SW_GUARDED_BY( _mutex ); ///< `copyLastFailures` — 묶음 끝마다 통째로 바꾼다
        DelegateSlot<ShaderRecompiledDelegate>       _onAnyRecompiled;
        string                                       _label;
        atomic<bool>                                 _bInitialized{ SW_FALSE }; ///< 시작 · 종료가 쓰고 update 가 잠금 없이 읽는다 — 원자값
        atomic<uint32>                               _completedPassCount{ 0 };  ///< 게임 스레드의 `update` 가 올리고 감시 값이 읽는다
    };
} // namespace sw
