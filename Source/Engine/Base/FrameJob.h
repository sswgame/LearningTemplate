/**
 * @file FrameJob.h
 * @brief 주인이 프레임 안에서 워커에 넘기고 뒤에서 기다리는 일 하나입니다(태스크 여럿일 수 있다).
 * @details 넘기기 · 작업 풀이 없을 때 그 자리에서 돌리기 · 기다리기 · 소멸할 때 기다리기를 이 형식이 합니다. 유니티 `JobHandle` · 언리얼 `FGraphEventRef` 자리입니다.
 *          일이 읽는 다른 멤버보다 뒤에 선언하면(먼저 소멸한다) 주인의 소멸자에 기다림을 따로 적지 않습니다.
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
        /** @param pName 태스크 · 스테이지 이름(문자열 리터럴 — 포인터를 든다) */
        explicit FrameJob( const utf8* pName );
        /** @brief 넘긴 일을 기다립니다. */
        ~FrameJob();
        FrameJob( const FrameJob& )            = delete;
        FrameJob& operator=( const FrameJob& ) = delete;

        /** @brief @p body 를 워커에 넘깁니다. 작업 풀이 없거나(테스트 · 도구) 태스크를 받지 않으면(종료 중) 그 자리에서 돌립니다. 기다리기 전에 여러 번 부를 수 있습니다. */
        void launch( const Delegate<void()>& body );
        /** @brief 0 ~ @p count 를 블록으로 나눠 워커에 넘깁니다. 그 자리에서 돌리는 조건은 `launch` 와 같습니다. */
        void launchParallel( uint32 count, const Delegate<void( uint32, uint32 )>& body );
        /** @brief 넘긴 일이 끝나길 기다립니다. 결과는 남습니다(`finish`). 몇 번을 불러도 됩니다. 프레임 안의 합류라 Low 태스크(백그라운드 I/O)는 돕지 않습니다. */
        void wait();
        /** @brief 기다린 뒤, 넘기고 아직 마치지 않은 일이 있었으면 true 입니다(넘긴 묶음마다 한 번). 결과를 쓰거나 버리는 쪽이 부릅니다. */
        [[nodiscard]] bool finish();
        /** @brief 넘기고 아직 `finish` 하지 않았으면 true 입니다(워커가 끝났는지와는 무관). */
        bool isPending() const { return _bPending == SW_TRUE; }

    private:
        struct State; ///< 스테이지. 정의는 FrameJob.cpp(헤더가 TaskHandle.h 를 끌지 않는다)

        unique_ptr<State> _state;
        const utf8*       _pName;
        uint8             _bPending;   ///< 넘기고 아직 `finish` 하지 않았다
        uint8             _bOnWorkers; ///< 워커에 넘긴 태스크를 아직 기다리지 않았다
    };
} // namespace sw
