/**
 * @file OnlineLoadStatus.h
 * @brief 화면이 읽는 온라인 목록 모델(서버 목록 · 친구 목록)의 받기 상태 · 마지막 오류 · 판 번호입니다. 모델이 멤버로 들고, 바뀔 때마다 판이 올라 화면이 다시 그릴지 판단한다(`UIModelScreen`).
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"

namespace sw
{
    /**
     * @struct OnlineLoadStatus
     * @brief 한 번에 요청 하나만 묻는 모델의 받기 상태입니다. 묻는 중(`Pending`)에는 다시 묻지 않는다(응답이 겹쳐 낡은 것이 새것을 덮지 않게 한다).
     */
    struct OnlineLoadStatus
    {
        AsyncLoadState _state{ AsyncLoadState::Idle };
        uint16         _errorCode{ OnlineError::kOk };
        uint64         _revision{ 0 };

        bool isPending() const { return _state == AsyncLoadState::Pending; }
        /** @brief 한 번 받았거나 실패로 끝났습니다(아직 묻지 않았거나 묻는 중이 아니다). */
        bool isCompleted() const { return _state == AsyncLoadState::Ready || _state == AsyncLoadState::Failed; }

        /** @brief 묻기 시작합니다. 판을 올려 로딩 표시를 그리게 한다. */
        void begin()
        {
            _state     = AsyncLoadState::Pending;
            _errorCode = OnlineError::kOk;
            ++_revision;
        }
        /** @brief 받았습니다. */
        void finish()
        {
            _state     = AsyncLoadState::Ready;
            _errorCode = OnlineError::kOk;
            ++_revision;
        }
        /** @brief @p errorCode 로 실패했습니다. 모델은 낡은 목록을 함께 비운다. */
        void fail( uint16 errorCode )
        {
            _state     = AsyncLoadState::Failed;
            _errorCode = errorCode;
            ++_revision;
        }
        /** @brief 상태는 그대로이고 내용(알림으로 바뀐 줄)만 바뀌었습니다. */
        void touch() { ++_revision; }
    };
} // namespace sw
