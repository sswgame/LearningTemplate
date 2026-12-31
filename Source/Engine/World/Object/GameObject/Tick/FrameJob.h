/**
 * @file FrameJob.h
 * @brief 주인이 프레임 안에서 워커에 넘기고 뒤에서 기다리는 일 하나입니다(태스크 여럿일 수 있다).
 * @details 넘기기 · 작업 풀이 없을 때 그 자리에서 돌리기 · 기다리기 · 소멸할 때 기다리기를 이 형식이 합니다. 유니티 `JobHandle` · 언리얼 `FGraphEventRef` 자리입니다.
 *          `FrameJob` 은 본문이 주인의 멤버를 읽으므로 같은 프레임에 합류하는 일에 씁니다. 읽는 멤버보다 뒤에 선언하면(먼저 소멸한다) 주인의 소멸자에 기다림을 따로 적지 않습니다.
 *          본문에서 부른 오브젝트 · 컴포넌트 파괴는 병렬 틱처럼 요청으로만 기록됩니다(`StructuralChangeBuffer::isInParallelTick`). 다만 일이 도는 동안 큐를 비우면 요청이 그 비우기에
 *          드는지는 스레드 시간에 달려 프레임까지는 약속하지 못합니다. 지울 것은 결과에 담고 `finish` 한 뒤 지웁니다.
 *          프레임을 넘겨 도는 일은 `SnapshotFrameJob` 입니다. 입력 · 출력을 일 객체가 갖고 본문이 함수 포인터라 주인 객체에 닿지 못합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    /** @class FrameJob @brief 파일 머리말 참고. 넘기기 · 기다리기는 주인 스레드 하나만 합니다. */
    class SW_API FrameJob
    {
    public:
        /** @param pName 태스크 · 태스크 그룹 이름(문자열 리터럴 — 포인터를 든다) */
        explicit FrameJob( const utf8* pName );
        /** @brief 넘긴 일을 기다립니다. */
        ~FrameJob();
        FrameJob( const FrameJob& )            = delete;
        FrameJob& operator=( const FrameJob& ) = delete;

        /** @brief @p body 를 워커에 넘깁니다. 작업 풀이 없거나(테스트 · 도구) 태스크를 받지 않으면(종료 중) 그 자리에서 돌립니다. 기다리기 전에 여러 번 부를 수 있습니다. */
        void launch( const Delegate<void()>& body );
        /** @brief 0 ~ @p count 를 블록으로 나눠 워커의 High 줄에 넘깁니다(같은 프레임에 합류하는 짧은 블록이 겹쳐 도는 물리 잡 뒤에 서지 않는다). 그 자리에서 돌리는 조건은 `launch` 와 같습니다. */
        void launchParallel( uint32 count, const Delegate<void( uint32, uint32 )>& body );
        /**
         * @brief @p body 를 Low 줄에 넘깁니다. 끝났는지는 `isDone` 으로 묻고 프레임은 기다리지 않습니다. 그 자리에서 돌리는 조건은 `launch` 와 같습니다.
         * @details 프레임의 합류(틱 · 병렬 for)는 Low 줄을 돕지 않아 게임 스레드가 이 일을 집지 않는다. 틱 안에서 넘기면 틱 태스크의 자식이 되어 프레임이 기다리므로 틱 뒤에 부른다
         *          (`TickContext::deferPostTickOnComponent`). `isBackgroundAvailable` 이 false 면 부르지 않고 그 자리에서 한다.
         */
        void launchBackground( const Delegate<void()>& body );
        /** @brief 프레임을 넘겨 돌릴 워커가 있으면 true 입니다. 결정적 실행은 결과가 드러나는 프레임이 워커 속도에 달리지 않게 false 입니다. */
        static bool isBackgroundAvailable();
        /** @brief 넘긴 본문이 모두 끝났으면(넘긴 것이 없어도) true 입니다. 이때 `finish` 는 기다리지 않습니다. */
        bool isDone() const;
        /** @brief Low 줄에 넘긴 것이 아직 끝나지 않았으면 true 입니다. 이때 기다리면 부른 스레드가 Low 줄의 긴 일을 집으므로 프레임은 다음으로 넘깁니다. */
        bool isRunningInBackground() const { return _bBackground == SW_TRUE && isDone() == false; }
        /** @brief 넘긴 일이 끝나길 기다립니다. 결과는 남습니다(`finish`). 몇 번을 불러도 됩니다. 프레임 안의 합류라 Low 태스크(백그라운드 I/O)는 `launchBackground` 로 넘긴 것이 있을 때만 돕습니다. */
        void wait();
        /** @brief 기다린 뒤, 넘기고 아직 마치지 않은 일이 있었으면 true 입니다(넘긴 묶음마다 한 번). 결과를 쓰거나 버리는 쪽이 부릅니다. */
        [[nodiscard]] bool finish();
        /** @brief 넘기고 아직 `finish` 하지 않았으면 true 입니다(워커가 끝났는지와는 무관). */
        bool isPending() const { return _bPending == SW_TRUE; }

    private:
        struct State; ///< 태스크 그룹 · 넘긴 본문의 사본. 정의는 FrameJob.cpp(헤더가 TaskHandle.h 를 끌지 않는다)

        /** @brief `launch` · `launchBackground` 의 몸통입니다. @p bBackground 면 Low 줄에 넘깁니다. */
        void launchSingle( const Delegate<void()>& body, bool bBackground );

    private:
        unique_ptr<State> _state;
        const utf8*       _pName;
        uint8             _bPending;    ///< 넘기고 아직 `finish` 하지 않았다
        uint8             _bOnWorkers;  ///< 워커에 넘긴 태스크를 아직 기다리지 않았다
        uint8             _bBackground; ///< 그 가운데 Low 줄에 넘긴 것이 있다
    };

    /**
     * @class SnapshotFrameJob
     * @brief 입력 · 출력을 스스로 갖는 프레임 일입니다. 프레임을 넘겨 도는 일에 씁니다(유니티 Job 이 `NativeArray` 만 받는 자리, 언리얼 씬 프록시 사본).
     * @details 본문은 캡처 없는 함수라 주인의 멤버를 읽을 수 없습니다. 입력은 `launch` 의 채우기 함수만 고치고, 그 밖에서는 `getInput` 으로 읽기만 합니다.
     *          출력은 `finish` 가 합류한 뒤에만 내줍니다. 입력에는 값 · 핸들 · `shared_ptr` 만 담습니다(생포인터는 일이 도는 사이 놓일 수 있다).
     *          입력은 넘긴 뒤에도 남아, 바뀐 칸만 고치는 큰 표를 프레임마다 통째로 베끼지 않습니다. 넘기기 · 기다리기는 주인 스레드 하나만 합니다.
     */
    template <typename TInput, typename TOutput>
    class SnapshotFrameJob
    {
    public:
        using Body = void ( * )( const TInput&, TOutput& );

        /** @param pName 태스크 · 태스크 그룹 이름(문자열 리터럴) */
        SnapshotFrameJob( const utf8* pName, Body pBody )
            : _input{}
            , _output{}
            , _pBody{ pBody }
            , _job{ pName }
        {
        }
        /** @brief 입출력이 사라지기 전에 넘긴 일을 기다립니다. */
        ~SnapshotFrameJob() { _job.wait(); }
        SnapshotFrameJob( const SnapshotFrameJob& )            = delete;
        SnapshotFrameJob& operator=( const SnapshotFrameJob& ) = delete;

        /** @brief 앞 일을 기다려 마치고(거두지 않은 결과는 버린다) 이 스레드에서 @p fill( 입력, 출력 )을 부른 뒤, true 면 본문을 워커에 넘깁니다. */
        template <typename TFill>
        void launch( TFill&& fill )
        {
            (void)_job.finish();
            if ( fill( _input, _output ) )
                _job.launch( SW_DELEGATE_METHOD( Delegate<void()>, &SnapshotFrameJob::run, this ) );
        }
        /** @brief `launch` 와 같되 Low 줄에 넘깁니다(`FrameJob::launchBackground`). 앞 일이 끝난 뒤(`isDone`)에 부르면 기다리지 않습니다. */
        template <typename TFill>
        void launchBackground( TFill&& fill )
        {
            (void)_job.finish();
            if ( fill( _input, _output ) )
                _job.launchBackground( SW_DELEGATE_METHOD( Delegate<void()>, &SnapshotFrameJob::run, this ) );
        }
        /** @brief 프레임을 넘겨 돌릴 워커가 있으면(`FrameJob::isBackgroundAvailable`) `launchBackground`, 없으면 `launch` 입니다. */
        template <typename TFill>
        void launchBackgroundIfAvailable( TFill&& fill )
        {
            if ( FrameJob::isBackgroundAvailable() )
                launchBackground( fill );
            else
                launch( fill );
        }
        /** @brief 넘긴 본문이 끝났으면(넘긴 것이 없어도) true 입니다. */
        bool isDone() const { return _job.isDone(); }
        /** @brief 입력입니다. 일이 도는 동안에도 읽을 수 있습니다. */
        const TInput& getInput() const { return _input; }
        /** @brief 넘긴 일을 기다립니다. 거두지 않은 일이 있었으면 그 출력(다음 `launch` · `reset` 전까지), 없으면 nullptr 입니다. */
        [[nodiscard]] const TOutput* finish() { return _job.finish() ? &_output : nullptr; }
        /** @brief `finish` 와 같되 출력을 @p outOutput 으로 옮깁니다. 큰 결과를 게임 스레드가 베끼지 않는다. 거두지 않은 일이 없었으면 false 이고 그대로 둡니다. */
        [[nodiscard]] bool tryTake( TOutput& outOutput )
        {
            if ( _job.finish() == false )
                return false;
            outOutput = std::move( _output );
            return true;
        }
        /** @brief 기다린 뒤 결과를 버리고 입력 · 출력을 비웁니다. */
        void reset()
        {
            (void)_job.finish();
            _input  = TInput{};
            _output = TOutput{};
        }
        /** @brief 씬 매니저가 기다릴 일입니다(`ISceneSubsystem::findFrameJob`). */
        FrameJob* getFrameJob() { return &_job; }

    private:
        void run() { _pBody( _input, _output ); }

    private:
        TInput   _input;
        TOutput  _output;
        Body     _pBody;
        FrameJob _job;
    };
} // namespace sw
