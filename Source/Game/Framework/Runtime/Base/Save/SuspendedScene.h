/**
 * @file SuspendedScene.h
 * @brief 떠나며 찍어 두고 돌아올 때 되살리는 씬 하나입니다 — 미니게임이 덮은 씬(`MinigameStack`)과 월드 이동으로 떠난 씬(`WorldSubsystem`)이 함께 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    class IGameStateHost;
    class Scene;
    class StateIO;
    struct SaveBody;

    /**
     * @brief 찍어 둔 씬입니다 — 씬 경로와 봉투.
     * @details 봉투는 둘이다. 이 실행에서 찍은 것은 `_snapshot` 으로 되살리고(모든 상태), 세이브 파일에는 세이브 목적의 `_saveSnapshot` 을 싣는다(스냅숏 목적은 같은 실행 안에서만 쓴다 —
     *          `SerializePurpose`). 세이브에서 되살린 것은 `_saveSnapshot` 만 있다.
     */
    struct SW_GAME_API SuspendedScene
    {
        string        _scenePath;                ///< 다시 열 씬(에셋 id)
        vector<uint8> _snapshot;                 ///< 찍은 씬(`SerializePurpose::Snapshot`). 세이브에서 되살린 것이면 비었다
        vector<uint8> _saveSnapshot;             ///< 찍은 씬(`SerializePurpose::SaveGame`). 세이브에 싣지 않을 것이면 비었다
        uint8         _bServerWorld{ SW_FALSE }; ///< 서버의 월드에서 찍었다(`SceneNetContextSubsystem::isServerWorld`) — 돌아온 씬도 서버의 것이다. 서버의 월드에서는 저장이 막혀 세이브에 실리지 않는다

        /**
         * @brief 활성 씬 @p scene 을 @p host 로 찍어 채웁니다. 찍지 못하면 false 입니다(까닭은 찍기가 남긴다).
         * @param playTime 세이브 봉투의 머리에 적을 플레이 시간(초)입니다.
         * @param pOutSaveBody 있으면 세이브 목적의 본문도 찍어 여기 두고 `_saveSnapshot` 을 채웁니다 — 저장이 막힌 동안에는 청하지 않는다. 봉투의 칸 스택 · 월드 상태는 비었다(바깥 세이브의 머리가 따로 든다).
         */
        [[nodiscard]] bool capture( IGameStateHost& host, const Scene& scene, float64 playTime, SaveBody* pOutSaveBody );
        /** @brief 찍은 씬이 활성이 된 자리에서 되살리기를 시작합니다(`IGameStateHost::beginRestore`). 이 실행에서 찍은 스냅숏이 없으면 세이브 봉투로 되살린다. */
        void beginRestore( IGameStateHost& host ) const;
        /** @brief 되살린 씬 @p scene 이 서버의 월드에서 찍은 것이면 그렇게 표시합니다. */
        void applyServerWorld( const Scene& scene ) const;
        /** @brief 세이브에 싣는 사본입니다 — 스냅숏 목적의 봉투를 뺀다(`serializeSaved` 가 싣지 않는다). */
        SuspendedScene makeSaved() const;
        /** @brief 씬 경로와 세이브 봉투를 싣습니다. 안에 든 옛 판 봉투는 바깥 봉투처럼 한 번 올린다. 봉투가 비었으면 거절합니다. */
        void serializeSaved( StateIO& io );
        /** @brief 씬을 GUID 참조로 놓습니다 — 세이브가 남은 뒤 씬을 옮겨도 풀린다. 읽을 때 풀리지 않거나 빈 씬이면 거절합니다. */
        static void serializeScenePath( StateIO& io, string& inoutScenePath );
    };
} // namespace sw
