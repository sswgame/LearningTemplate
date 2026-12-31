/**
 * @file DebugSceneStatLines.h
 * @brief 디버그 HUD 의 씬 통계 줄 가운데 값을 세는 본문입니다(`DebugSceneStatLines`). 입력을 받아 적기만 해 단위 테스트가 부릅니다.
 * @details HUD 섹션(`*DebugSections.cpp`)이 활성 씬 · 엔진 서비스를 찾아 넘깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class DebugHUDSectionWriter;
    class FrameProfilerSubsystem;
    class GameObjectManager;
    class Scene;
    class SceneIterationKey;
    class ScenePhysicsSubsystem;

    struct AudioEngineStats;
    struct NetStatsReport;
    struct RenderFrameStats;
    struct SceneDrawRecord;

    /** @brief 레벨 하나가 내는 드로우 · 삼각형입니다. */
    struct DebugLevelDrawCost
    {
        uint64 _triangleCount{ 0 };
        uint32 _drawCount{ 0 }; ///< 그 레벨 안에서 서로 다른 배치 키의 수
    };

    /** @struct DebugSceneStatLines @brief 파일 머리말 참고. 게임 스레드에서 부릅니다. */
    REFLECT( DevReflect )
    struct SW_DEV_TOOLS_API DebugSceneStatLines
    {
        REFLECT_BODY( DevReflect );
        /** @brief 컴포넌트 형식 하나의 씬 안 수입니다. */
        struct TypeCount
        {
            hashed_string _name;
            uint32        _count{ 0 };
            uint32        _tickingCount{ 0 }; ///< 주 틱에 참여하는 수(`Component::canEverTick`)
        };

        /**
         * @brief 씬의 오브젝트 · 컴포넌트 수입니다. 구조 세대(`GameObjectManager::getStructureGeneration`)가 같으면 다시 세지 않습니다.
         * @details 생성 · 파괴 · 컴포넌트 붙이기와 떼기가 세대를 올리므로 수가 바뀌는 경우를 놓치지 않는다. 세대는 매니저끼리 겹치지 않아 씬을 바꿔도 맞다.
         */
        struct ObjectCount
        {
            uint64 _structureGeneration{ 0 }; ///< 센 때의 세대. 0 은 나오지 않는 값이다
            uint32 _objectCount{ 0 };
            uint32 _componentCount{ 0 };
        };

        /** @brief 오브젝트 · 컴포넌트 수입니다. `objects`(기본으로 켜짐)와 `levels` 섹션이 함께 씁니다. */
        static const ObjectCount& countObjects( const SceneIterationKey& key, const GameObjectManager& manager );
        /** @brief 광원 · 그림자를 내는 광원 수와, @p pStats 가 있으면 이름에 `Shadow` 가 든 패스 · 드로우 수를 적습니다. */
        static void writeLights( DebugHUDSectionWriter& writer, const GameObjectManager& manager, const RenderFrameStats* pStats );
        /** @brief 효과(재생 중) · 방출기 · 이번 재생에서 만든 입자 수를 적습니다(살아 있는 수는 GPU 에만 있다). */
        static void writeParticles( DebugHUDSectionWriter& writer, const GameObjectManager& manager );
        /** @brief 연결 수 · 초당 송수신 · 복제 셈을 적습니다. @p pReport 가 없으면(세션 없음) `off` 입니다. */
        static void writeNetwork( DebugHUDSectionWriter& writer, const NetStatsReport* pReport );
        /** @brief 보이스 · 이벤트 인스턴스 · 버린 이벤트 수를 적습니다. @p pStats 가 없으면(오디오 없음) `service: none` 입니다. */
        static void writeAudio( DebugHUDSectionWriter& writer, const AudioEngineStats* pStats );
        /** @brief 바디 · 컴포넌트 · 접촉 · 스텝 수를 적습니다(깨움 · 잠듦은 감시 값 묶음 `Physics` 가 붙인다). */
        static void writePhysics( DebugHUDSectionWriter& writer, const ScenePhysicsSubsystem& physics );
        /**
         * @brief 직전 프레임의 생성 · 파괴 수와 일괄 틱 시간이 긴 타입(@p listType 가운데 HUD 는 @p maxTypes 개까지)을 시간 · 틱 수로 적습니다. 가상 틱 타입은 구간이 없어 나오지 않습니다.
         * @details 프로파일러가 꺼져 있으면 `profiler: off` 만 적습니다.
         */
        static void writeTickCost( DebugHUDSectionWriter& writer, const FrameProfilerSubsystem& profiler, const vector<TypeCount>& listType, size_t maxTypes );

        /**
         * @brief 레벨(0 = 영속, 그 뒤 @p listSubLevelName)마다 드로우 · 삼각형 · 메시 메모리(CPU 정점 + 인덱스) · 검증 오류를 적습니다.
         * @details 드로우 · 삼각형은 `GPUSceneBuilder::collectMainViewDraws` 의 값이라 검사 구성(SW_DO_CHECKS)에만 있습니다.
         * @param bMergeAcrossMaterials 렌더러가 머티리얼을 넘어 배치를 묶는가(네이티브 bindless 장치)
         */
        static void writeLevelCosts( DebugHUDSectionWriter& writer, Scene& scene, const vector<string>& listSubLevelName, bool bMergeAcrossMaterials );

    private:
        /** @brief 드로우 @p listDraw 를 레벨(`listLevel[i]` = i 번째 드로우의 레벨 번호)마다 셉니다(@p levelCount 칸). 드로우 기록이 없는 구성(SW_DO_CHECKS 꺼짐)에서는 빈 목록입니다. */
        FUNCTION( TestCallable )
        static void collectLevelDrawCosts( const vector<SceneDrawRecord>& listDraw, const vector<uint32>& listLevel, uint32 levelCount, vector<DebugLevelDrawCost>& outListCost );
    };
} // namespace sw
