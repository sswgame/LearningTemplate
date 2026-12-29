/**
 * @file EditorBackgroundJob.h
 * @brief 워커가 만들고 게임 스레드가 가져가는 에디터 백그라운드 잡의 공통 뼈대입니다.
 *
 * @details 에디터의 파일 스캔과 로컬라이즈 로드 같은 잡은 모두 같은 규약을 쓴다. 게임 스레드가 `start()` 로 입력을
 *          싣고 세대를 올리면, 워커가 그 세대의 결과를 만들어 싣고, 게임 스레드가 `take()` 로 가져간다. 락, 세대 확인,
 *          플래그 전환을 잡마다 복사하면 한 곳만 틀려도 결과를 잃거나 오래된 세대의 결과가 섞이는 버그가 난다.
 *          그래서 규약은 여기 한 곳에 두고, 잡은 입력 형식과 본문 함수 하나만 가진다. 일이 본문 한 번이면 파생 클래스 없이
 *          `EditorBackgroundJob<입력, 결과>` 를 멤버로 들고 `start<&본문>( 이름, 입력 )` 을 부른다.
 *
 * @note 이 헤더는 구체적인 잡이나 에디터 UI 에 의존하지 않는다. 그래서 단위 테스트가 ImGui 를 끌어오지 않고 규약만
 *       따로 검증할 수 있다.
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskArgs.h"
#include "Core/Task/TaskHandle.h"

#include "Editor/Base/EditorSubsystem.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    /**
     * @class EditorBackgroundJobSubsystem
     * @brief 에디터가 낸 백그라운드 잡의 태스크 그룹과 협조 중단 신호의 주인입니다. 에디터 범위에 하나 — 컨텍스트 종료가 이 태스크 그룹만 기다린다(엔진 전체 대기는 영구 태스크까지 기다린다).
     */
    class EditorBackgroundJobSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "EditorBackgroundJobSubsystem", MemoryTag::Editor );

        void resetToFreshEditor() override {} // 도는 잡은 종료가 기다려야 한다 — 태스크 그룹을 새로 만들면 기다릴 잡을 잃는다

        /** @brief 낸 잡의 태스크 그룹입니다(게임 스레드에서 낸다 — `TaskSubsystem::addToTaskGroup`). */
        TaskGroupHandle&       getTaskGroup() { return _taskGroup; }
        const TaskGroupHandle& getTaskGroup() const { return _taskGroup; }

        /**
         * @brief 잡 본문을 @p after 가 끝난 뒤에 TaskSubsystem 워커에서 돌리고 낸 잡의 핸들을 돌려줍니다. @p after 가 빈 핸들이면 바로 돈다.
         *        같은 파일에 쓰는 잡처럼 낸 차례대로 끝나야 하는 잡을 잇는다. TaskSubsystem 가 없으면(테스트 · 초기화 전) 같은 스레드에서 바로 돌리고 빈 핸들을 돌려준다.
         * @details 작업 시스템은 부르는 스레드(에디터 서비스 범위를 등록한 스레드)에서 찾는다 — 워커 본문은 범위를 찾지 않는다(`findEditorScope`).
         */
        [[nodiscard]] static TaskHandle submitAfter( string_view name, const TaskArgsDelegate& delegate, const TaskArgs& args, const TaskHandle& after );

        /** @brief 잡을 바로 내되 @p inoutJobGroup 에도 넣습니다(잡 객체 하나의 태스크 그룹 — `EditorBackgroundJobSubsystem::wait` 이 그 잡만 기다린다). 게임 스레드에서 부른다. */
        static void submit( string_view name, const TaskArgsDelegate& delegate, const TaskArgs& args, TaskGroupHandle& inoutJobGroup );

        /**
         * @brief 잡 객체 하나가 낸 잡이 모두 끝날 때까지 기다립니다(기다리는 동안 다른 태스크를 돕는다). 작업 시스템이 없으면(테스트 — 제출 자리에서 이미 돌았다) 바로 돌아갑니다.
         * @details 결과를 주기적으로 묻고 잠드는 대기(`take` + 잠자기)를 대신한다 — 끝나는 순간 돌아온다.
         */
        static void wait( const TaskGroupHandle& jobGroup, string_view owner );

        /**
         * @brief 에디터가 낸 모든 잡에게 "종료가 시작됐다"는 협조 신호를 올립니다. 잡 본문(긴 스캔 · 파싱)이 `getStopSignal` 로 받은 신호를 읽고 일찍 끝낸다.
         * @details 종료 경로는 에디터 모듈을 내리기 앞에서 엔진 전체 태스크를 기다린다(`GameHostLoop::flushRenderWorkers`). 신호가 없으면 에디터 잡(자산 참조 색인 스캔 등)이
         *          끝까지 돌아 다른 GPU · 빌드 작업과 겹칠 때 그 대기 시한을 넘겼다(`Task fencing timeout`). 에디터 범위가 없으면(테스트) 아무것도 하지 않는다.
         */
        static void requestStop();

        /** @brief 에디터 잡 하나가 제출 때 잡아 둔 중단 신호입니다(`beginRequest` 가 채운다). 에디터 범위가 없으면 nullptr — 멈출 일이 없다. */
        [[nodiscard]] static StopToken getStopSignal();

    private:
        /** @brief 중단 신호입니다. `EditorBackgroundJobSubsystem::requestStop` 이 올린다(내리지 않는다). */
        StopSource&       getStopSource() { return _stop; }
        const StopSource& getStopSource() const { return _stop; }

    private:
        TaskGroupHandle _taskGroup{};
        StopSource      _stop{};
    };

    /** @brief `EditorBackgroundJob::take` 가 한 번에 돌려주는 잡 상태입니다. */
    ENUM()
    enum class EditorJobPoll : uint8
    {
        Idle,    ///< 요청이 없거나 결과를 이미 가져갔습니다.
        Running, ///< 워커가 아직 실행 중입니다.
        Ready,   ///< 결과를 꺼냈습니다.
    };

    /**
     * @class EditorBackgroundJob
     * @brief 워커가 만들고 게임 스레드가 가져가는 잡의 공통 뼈대입니다. 락, 세대, 완료 플래그를 담당합니다.
     * @details 상태를 `shared_ptr` 로 보관해 워커에 넘긴다. 잡 객체(패널 멤버)가 먼저 사라져도 워커는 유효한 메모리에 쓰고
     *          끝난다. 세대 번호는 "요청이 갱신되었으니 오래된 워커의 결과는 버린다" 는 뜻이다.
     * @tparam TInput  워커에 넘길 입력입니다. 게임 스레드가 찾은 서비스 포인터도 여기 싣는다.
     * @tparam TResult 워커가 만들어 낼 결과입니다.
     */
    template <typename TInput, typename TResult>
    class EditorBackgroundJob
    {
    public:
        /**
         * @brief 워커가 도는 본문의 꼴입니다. 입력 사본과 이 요청의 중단 신호를 받아 결과를 돌려준다. 값이 없으면 싣지 않는다(잡은 `Running` 으로 남는다).
         * @details 중단 신호에 무엇을 할지(결과를 버린다 · 그래도 싣는다 · 일부만 건너뛴다)는 잡마다 달라 본문이 정한다.
         *          워커는 에디터 범위를 찾지 않으므로 서비스 포인터는 게임 스레드가 입력에 실어 온다.
         */
        using JobFunction = optional<TResult> ( * )( const TInput& input, const StopToken& stopToken );

        /** @brief 빈 잡을 만듭니다. */
        EditorBackgroundJob()
            : _pState{ sw::make_shared<State>() }
        {
        }

        /**
         * @brief 입력을 싣고 세대를 올린 뒤 본문 @p Job 을 워커에 냅니다(게임 스레드). 앞 요청의 결과는 버려진다(`publish` 가 옛 세대를 버린다).
         * @details 본문은 템플릿 인자로 받는다. 람다 캡처를 델리게이트에 실으면 힙에 올라가고, 위치 인자(`TaskArgs` 번호)를 잡마다 손으로 풀면
         *          번호가 어긋나도 컴파일되어 런타임에 깨졌다. 인자는 상태 · 세대 둘뿐이고 그 풀기는 `runJob` 한 곳이다.
         */
        template <JobFunction Job>
        void start( string_view name, TInput input )
        {
            const uint32 generation = beginRequest( std::move( input ) );
            EditorBackgroundJobSubsystem::submit( name, SW_DELEGATE_FUNCTION( TaskArgsDelegate, &runJob<Job> ), TaskArgs::make( _pState, generation ), _jobGroup );
        }

        /**
         * @brief 완료된 결과를 가져오고, 그 순간의 잡 상태를 돌려줍니다.
         * @details 결과 유무와 대기 여부를 같은 락 안에서 한 번에 읽는다. 따로 읽으면(`take` 가 false 인 뒤 `isPending` 을 부르면)
         *          그 사이 워커가 끝나 "대기 아님 · 결과는 아직 안 꺼냄" 이 보이고, 그 틈에 새 요청을 올리면 끝난 결과를 읽지도 못하고 버린다.
         *          그래서 "비었으면 요청" 같은 판단은 이 반환값 하나로 한다.
         *          `Ready` 이면 @p outResult 에 결과가 들어 있고 완료 플래그가 해제된다(같은 결과를 두 번 주지 않는다).
         *          `Running` 이면 워커가 아직 실행 중이고, `Idle` 이면 요청이 없거나 결과를 이미 가져갔다. 이 둘이면 @p outResult 는 그대로다.
         */
        EditorJobPoll take( TResult& outResult )
        {
            if ( _pState == nullptr )
                return EditorJobPoll::Idle;

            ScopedLock<mutex> lock{ _pState->_mutex };
            if ( _pState->_bReady == SW_FALSE )
                return _pState->_bPending == SW_TRUE ? EditorJobPoll::Running : EditorJobPoll::Idle;

            outResult          = std::move( _pState->_result );
            _pState->_result   = TResult{};
            _pState->_bReady   = SW_FALSE;
            _pState->_bPending = SW_FALSE;
            return EditorJobPoll::Ready;
        }

        /**
         * @brief 낸 잡이 끝날 때까지 기다린 뒤 `take` 합니다. 종료 · 정지처럼 결과가 나야 다음으로 가는 자리가 씁니다 — 프레임 루프는 `take` 로 묻는다.
         * @details 잡이 결과를 싣지 않고 끝났으면(중단 신호 · 낡은 세대) `Running` 이 그대로 돌아온다 — 다시 기다려도 바뀌지 않으므로 부르는 쪽은 그때 멈춘다.
         */
        EditorJobPoll waitAndTake( TResult& outResult )
        {
            EditorBackgroundJobSubsystem::wait( _jobGroup, "EditorBackgroundJob::waitAndTake" );
            return take( outResult );
        }

        /**
         * @brief 낸 요청을 버립니다. 가져가지 않은 결과를 지우고 세대를 올려, 아직 도는 워커의 결과는 싣지 못한다(`publish` 가 옛 세대를 버린다). 게임 스레드에서 부른다.
         * @details 작업 단위(베이크 한 번)가 취소로 끝나면 그 단위의 결과가 다음 단위의 `take` 에 나오지 않게 한다. 결과에 번호를 따로 싣는 대신 세대 한 곳이 가른다.
         */
        void discard()
        {
            if ( _pState == nullptr )
                return;
            ScopedLock<mutex> lock{ _pState->_mutex };
            ++_pState->_generation;
            _pState->_result   = TResult{};
            _pState->_bPending = SW_FALSE;
            _pState->_bReady   = SW_FALSE;
        }

        /**
         * @brief 워커가 아직 실행 중이면 true 입니다. 화면 표시용입니다.
         * @details 이 값으로 요청 여부를 정하지 않는다 — 결과를 꺼내는 `take` 와 따로 읽으면 어긋난다. 판단에는 `take` 의 반환값을 쓴다.
         */
        bool isPending() const
        {
            if ( _pState == nullptr )
                return false;

            ScopedLock<mutex> lock{ _pState->_mutex };
            return _pState->_bPending == SW_TRUE;
        }

    protected:
        /** @brief 게임 스레드와 워커가 함께 보는 상태입니다. */
        struct State
        {
            mutable mutex          _mutex{};
            TInput _input          SW_GUARDED_BY( _mutex ){};
            TResult _result        SW_GUARDED_BY( _mutex ){};
            uint32 _generation     SW_GUARDED_BY( _mutex ){ 0 };
            StopToken _stopToken   SW_GUARDED_BY( _mutex ){}; ///< 종료가 시작되면 올라가는 신호(`EditorBackgroundJobSubsystem::requestStop`). 묶이지 않았으면 멈출 일이 없다
            uint8                  _bPending : 1 SW_GUARDED_BY( _mutex );
            uint8                  _bReady   : 1 SW_GUARDED_BY( _mutex );
            [[maybe_unused]] uint8 _reserved : 6;

            State()
                : _mutex{}
                , _input{}
                , _result{}
                , _generation{ 0 }
                , _bPending{ SW_FALSE }
                , _bReady{ SW_FALSE }
                , _reserved{ 0 }
            {
            }
        };

        /**
         * @brief 입력을 싣고 세대를 올립니다.
         * @return 워커에 넘길 세대 번호입니다.
         */
        uint32 beginRequest( TInput input )
        {
            StopToken         stopToken = EditorBackgroundJobSubsystem::getStopSignal();
            ScopedLock<mutex> lock{ _pState->_mutex };
            ++_pState->_generation;
            _pState->_input     = std::move( input );
            _pState->_result    = TResult{};
            _pState->_stopToken = std::move( stopToken );
            _pState->_bPending  = SW_TRUE;
            _pState->_bReady    = SW_FALSE;
            return _pState->_generation;
        }

        /** @brief 워커에서 호출합니다. 세대가 아직 유효하면 입력을 복사하고, 오래된 세대면 false 를 반환합니다. */
        [[nodiscard]] static bool tryGetInput( const shared_ptr<State>& pState, uint32 generation, TInput& outInput )
        {
            if ( pState == nullptr )
                return false;

            ScopedLock<mutex> lock{ pState->_mutex };
            if ( generation != pState->_generation )
                return false;

            outInput = pState->_input;
            return true;
        }

        /** @brief 워커에서 호출합니다. 이 잡이 잡아 둔 중단 신호의 사본입니다(새 요청이 칸을 덮어써도 이 사본은 유효하다). 긴 일에 신호 포인터로 넘긴다. */
        [[nodiscard]] static StopToken getStopSignal( const shared_ptr<State>& pState )
        {
            if ( pState == nullptr )
                return {};
            ScopedLock<mutex> lock{ pState->_mutex };
            return pState->_stopToken;
        }

        /** @brief 워커에서 호출합니다. 세대가 아직 유효하면 결과를 싣고 완료로 표시하며, 오래된 세대면 버립니다. */
        static void publish( const shared_ptr<State>& pState, uint32 generation, TResult&& result )
        {
            if ( pState == nullptr )
                return;

            ScopedLock<mutex> lock{ pState->_mutex };
            if ( generation != pState->_generation )
                return;

            pState->_result   = std::move( result );
            pState->_bReady   = SW_TRUE;
            pState->_bPending = SW_FALSE;
        }

    private:
        /** @brief `start` 가 낸 잡의 워커 쪽입니다. 낡은 세대면 본문을 돌리지 않고, 본문이 값을 돌려주면 싣는다. */
        template <JobFunction Job>
        static void runJob( const TaskArgs& args )
        {
            const shared_ptr<State> pState     = args.get<shared_ptr<State>>( 0 );
            const uint32            generation = args.get<uint32>( 1 );
            TInput                  input{};
            if ( tryGetInput( pState, generation, input ) == false )
                return;
            optional<TResult> result = Job( input, getStopSignal( pState ) );
            if ( result.has_value() )
                publish( pState, generation, std::move( *result ) );
        }

    protected:
        shared_ptr<State> _pState;
        TaskGroupHandle   _jobGroup; ///< 이 객체가 낸 잡(게임 스레드가 `start` 로 넣는다). 오래 사는 주인이라 한 태스크 그룹을 계속 쓴다
    };
} // namespace sw::editor
