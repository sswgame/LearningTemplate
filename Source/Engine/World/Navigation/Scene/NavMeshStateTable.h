/**
 * @file NavMeshStateTable.h
 * @brief 씬 하나에서 마련한 내비메시를 에이전트 종류로 찾는 표입니다. `SceneNavigationSubsystem` 이 값으로 들고, 비동기 경로 풀이(`NavPathSolver`)는 이 표만 받습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    struct NavMeshSettings;

    class NavMeshState;

    /** @class NavMeshStateTable @brief 파일 머리말 참고. 게임 스레드에서만 만집니다. */
    class SW_API NavMeshStateTable
    {
    public:
        /** @param settings 빈 종류 이름을 기본 종류로 푸는 설정. 이 표보다 오래 산다 */
        explicit NavMeshStateTable( const NavMeshSettings& settings );
        ~NavMeshStateTable();

        NavMeshStateTable( const NavMeshStateTable& )            = delete;
        NavMeshStateTable& operator=( const NavMeshStateTable& ) = delete;

        NavMeshState& add( unique_ptr<NavMeshState> pState );
        /** @brief 모두 놓습니다. 굽는 중인 타일은 기다립니다. */
        void clear();

        /** @brief 종류의 내비메시입니다. 빈 이름은 기본 종류다(`NavMeshSettings::findAgentType`). 마련하지 않았으면 nullptr 입니다. */
        NavMeshState* find( const hashed_string& agentType ) const;
        /** @brief 마련한 차례의 목록입니다. */
        const vector<unique_ptr<NavMeshState>>& getStates() const { return _listState; }

    private:
        const NavMeshSettings*           _pSettings;
        vector<unique_ptr<NavMeshState>> _listState;
    };
} // namespace sw
