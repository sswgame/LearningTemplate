/**
 * @file GameFrameworkSceneIterationAccess.h
 * @brief GameFramework 층(런타임 · 키트)의 씬 순회 주인이 씬 전체 순회 열쇠(`SceneIterationKey`)를 받는 곳입니다.
 * @details 엔진의 열쇠는 이 형식의 이름(`sw::GameFrameworkSceneIterationAccess`)만 친구로 알고, 어느 클래스가 씬을 도는지는 아래 친구 목록이 정한다.
 *          개발 도구 공급자(`DevSceneIterationAccess`)와 달리 누구나 꺼내 쓰지 못한다. 이 층에는 컴포넌트 틱 코드가 있어서다.
 */
#pragma once
#include "Engine/Foundation/SceneIterationKey.h"

namespace sw
{
    class GameStateSnapshot;
    class DestructionNetSession;
    class PairedAnimationReplicationServer;
    class PairedAnimationReplicationClient;
    class SequenceReplicationServer;
    class SequenceReplicationClient;

    /** @struct GameFrameworkSceneIterationAccess @brief 아래 GameFramework 주인에게만 씬 순회 열쇠를 냅니다. */
    struct GameFrameworkSceneIterationAccess
    {
    private:
        friend class GameStateSnapshot;                // 저장 · 복원(씬 오브젝트 직렬화, 컴포넌트 상태 캡처)
        friend class DestructionNetSession;            // 키트 NetDestruction. 파괴 넷 세션 시작 때 번호표 잡기
        friend class PairedAnimationReplicationServer; // 키트 NetPairedAnimation. 짝 애니 복제 시작 때 번호표 잡기
        friend class PairedAnimationReplicationClient; // 키트 NetPairedAnimation. 짝 애니 복제 시작 때 번호표 잡기
        friend class SequenceReplicationServer;        // 키트 NetSequence. 컷씬 복제 시작 때 번호표 잡기
        friend class SequenceReplicationClient;        // 키트 NetSequence. 컷씬 복제 시작 때 번호표 잡기

        static SceneIterationKey getKey() { return SceneIterationKey{}; }
    };
} // namespace sw
