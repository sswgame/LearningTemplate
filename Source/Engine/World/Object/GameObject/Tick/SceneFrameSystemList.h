/**
 * @file SceneFrameSystemList.h
 * @brief 씬에 붙은 프레임 시스템(`ISceneFrameSystem`)의 목록과 `SceneFrameStep::FrameSystems` 단계의 실행(접근 선언으로 묶은 파도, 병렬 시스템은 워커)입니다.
 * @details `GameObjectManager` 가 값 멤버로 들고 붙이기 · 떼기 · 찾기 API 를 그대로 넘긴다. 언리얼 Task Graph 의 선행 있는 태스크, 유니티 Job System 의 JobHandle 의존과 같은 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Diagnostics/Profiling/ProfileScopeID.h"
#include "Engine/World/Object/GameObject/Tick/SceneFrameAccess.h"

namespace sw
{
    class GameObjectManager;
    class ISceneFrameSystem;
    class ISceneParallelFrameSystem;
    class StructuralChangeBuffer;

    /** @brief 붙인 순서를 지키는 프레임 시스템 목록입니다. 소유하고, 오브젝트보다 먼저 비운다(시스템이 컴포넌트를 가리킬 수 있다). */
    class SW_API SceneFrameSystemList
    {
    public:
        /** @brief 한 파도에서 워커로 보낼 프레임 시스템 하나입니다 — 구간 값을 함께 복사해 든다(같은 파도의 시스템이 시스템을 붙이면 시스템 목록이 옮겨진다). */
        struct ParallelEntry
        {
            ISceneParallelFrameSystem* _pSystem{};
            ProfileScopeID             _scopeID; ///< 그 시스템의 `runOnAnyThread` 구간
        };

        SceneFrameSystemList();
        ~SceneFrameSystemList();
        SceneFrameSystemList( const SceneFrameSystemList& )            = delete;
        SceneFrameSystemList& operator=( const SceneFrameSystemList& ) = delete;

        /** @brief 이름 붙은 시스템입니다. 없으면 nullptr 입니다. */
        ISceneFrameSystem* find( const hashed_string& key ) const;
        /**
         * @brief 시스템을 붙입니다(소유). 같은 이름이 있거나 nullptr 이면 거절하고 false 입니다.
         * @details 접근 선언이 붙인 순서와 모순이면(이미 붙은 시스템이 읽는 종류를 새 시스템이 쓴다) 거절하고 오류를 남긴다. 구조를 쓰는 병렬 시스템도 거절한다.
         */
        [[nodiscard]] bool add( const hashed_string& key, unique_ptr<ISceneFrameSystem> pSystem );
        /** @brief 마지막으로 붙인 시스템입니다. 비었으면 nullptr 입니다. */
        ISceneFrameSystem* findLast() const;
        /** @brief 이름 붙은 시스템을 뗍니다. 단계가 도는 중이면 객체는 단계가 끝날 때까지 살려 두고 빈 칸만 남긴다. */
        void remove( const hashed_string& key );
        /** @brief 모든 시스템을 놓습니다. */
        void clear();
        bool isEmpty() const { return _listEntry.empty(); }
        /** @brief 붙은 시스템 가운데 하나라도 `ISceneFrameSystem::needsWholeFrameJobs` 면 true 입니다. */
        bool needsWholeFrameJobs() const;

        /**
         * @brief 붙인 순서의 파도로 시스템을 돌립니다. 접근이 겹치지 않는 병렬 시스템(`ISceneParallelFrameSystem`)은 같은 파도에서 워커로 간다.
         * @details 시스템이 시스템을 붙이거나 뗄 수 있다 — 붙인 것은 다음 프레임부터, 뗀 것은 빈 칸으로 남았다가 끝에 걷힌다. 컴포넌트 제거 동결은 부르는 쪽이 쥔다.
         * @param commandBuffer 워커 시스템의 틱 뒤 큐(매니저의 명령 버퍼)
         */
        void run( GameObjectManager& manager, StructuralChangeBuffer& commandBuffer, GameSeconds deltaTime );
        /** @brief 붙인 순서로 시스템마다 미뤄 둔 일을 끝냅니다(`ISceneFrameSystem::finishPendingJobs`). `run` 이 도는 중에는 부르지 않습니다. */
        void finishPendingJobs( GameObjectManager& manager );

    private:
        /** @brief 파도의 순서 목록입니다. 호출처가 재사용해도 됩니다(`rebuild` 가 비우고 채운다). */
        struct ParallelPlan
        {
            vector<vector<uint32>> _listWave; ///< 파도마다 그 파도에 든 시스템 번호(입력 순서대로)
            /** @brief 만드는 중 쓰는 칸 — 시스템마다 정해진 파도 번호입니다(프레임 사이에 용량을 둔다). */
            vector<uint32> _listWaveOf;

            /**
             * @brief 접근 선언의 목록(붙인 순서)으로 파도 계획을 다시 채웁니다. 계획의 시스템 번호는 @p listAccess 의 번호입니다.
             * @details 시스템 j 의 파도는 "앞 시스템 중 j 와 겹치는 것의 가장 늦은 파도 + 1" 이다. 겹침이 없으면 0.
             */
            SW_API void rebuild( span<const SceneFrameAccess> listAccess );
        };

        struct Entry
        {
            hashed_string                 _key;
            unique_ptr<ISceneFrameSystem> _pSystem;
            ProfileScopeID                _scopeID; ///< `runMain` · `runOnAnyThread` 구간(`GT.Scene.frameSystem.<키>`) — 붙일 때 한 번 받는다
        };

        /** @brief 뗀 빈 칸을 걷습니다(단계가 끝난 뒤). */
        void compactRetired();

    private:
        vector<Entry>                         _listEntry;
        ParallelPlan                          _parallelPlan;    ///< 목록이 바뀐 뒤 첫 `run` 에서만 다시 만든다(선언은 늘 같은 답이다)
        vector<SceneFrameAccess>              _listAccess;      ///< 계획을 만든 접근 선언(칸 번호가 `_listEntry` 와 같다)
        vector<ParallelEntry>                 _listParallelJob; ///< 한 파도의 워커 일 칸
        vector<unique_ptr<ISceneFrameSystem>> _listRetired;     ///< 도는 중에 뗀 시스템(단계 끝에 놓는다)
        uint8                                 _bRunning   : 1;
        uint8                                 _bPlanDirty : 1; ///< 붙이기 · 떼기 · 비우기 · 빈 칸 걷기 뒤에 선다 — 다음 `run` 이 계획을 다시 만든다
        [[maybe_unused]] uint8                _reserved   : 6;
    };
} // namespace sw
