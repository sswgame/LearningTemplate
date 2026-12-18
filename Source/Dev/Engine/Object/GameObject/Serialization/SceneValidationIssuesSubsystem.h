/**
 * @file SceneValidationIssuesSubsystem.h
 * @brief 월드(씬)마다 하나 있는 검증 결과 표입니다(`manager.getSubsystem<SceneValidationIssuesSubsystem>()`). 개발 전용 소스라 배포 구성은 짓지 않는다.
 * @details 결과를 쓰는 쪽은 오브젝트 검증(`ObjectValidation`)이고 읽는 쪽은 에디터(맵 검사 · 상태줄 · 인스펙터)다. 배포에서는 아무도 읽지 않아 이 표가 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Object/GameObject/Subsystem/ISceneSubsystem.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    class GameObjectManager;
} // namespace sw

namespace sw
{
    /**
     * @class SceneValidationIssuesSubsystem
     * @brief 월드(씬)마다 하나 있는 검증 결과 표입니다. 결과를 출처(오브젝트)마다 모으고, 같은 출처를 다시 검증하면 그 출처의 결과를 바꿉니다.
     * @details 출처마다의 결과라 월드가 소유한다 — 에디터 미리보기 창 · 씬 둘의 결과가 섞이지 않는다(언리얼 Map Check 의 월드별 메시지 로그).
     *          씬을 비우면(`GameObjectManager::clear`) 표도 비고, 오브젝트 파괴는 `GameObject` 소멸자가 자기 출처를 지운다(`ObjectValidation::removeGameObjectIssues`).
     *          여러 스레드(로드 워커)에서 쓸 수 있습니다.
     */
    class SW_DEV_ENGINE_API SceneValidationIssuesSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 검사 결과는 에디터 · 진단만 읽는다.
        /** @brief 이 서비스의 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        static constexpr const utf8*             kSubsystemName = "SceneValidationIssuesSubsystem";
        const utf8*                              getSubsystemName() const override { return kSubsystemName; }

        explicit SceneValidationIssuesSubsystem( GameObjectManager& manager );

        SceneValidationIssuesSubsystem( const SceneValidationIssuesSubsystem& )            = delete;
        SceneValidationIssuesSubsystem& operator=( const SceneValidationIssuesSubsystem& ) = delete;

        /** @brief 프레임마다 할 일이 없습니다(결과는 검증하는 쪽이 바꾼다). */
        void update( GameSeconds deltaTime ) override;
        /** @brief 씬을 비울 때 결과도 버립니다. */
        void onSceneCleared() override;

        /** @brief @p sourceID 의 결과를 @p listIssue 로 바꿉니다(비었으면 그 출처를 지운다). */
        void replaceIssues( uint64 sourceID, const vector<ValidationIssue>& listIssue );
        /** @brief 출처 하나의 결과를 지웁니다(오브젝트가 사라졌다). 표가 비었으면 잠금 하나로 끝납니다. */
        void removeSource( uint64 sourceID );
        /** @brief 모든 결과를 출처 순서 없이 모읍니다. */
        void collectIssues( vector<ValidationIssue>& outListIssue ) const;
        /** @brief 모든 결과의 수입니다. */
        uint32 getIssueCount() const;
        /**
         * @brief 결과가 바뀔 때마다 하나씩 오르는 번호입니다. 맵 검사 패널 · 상태줄은 번호가 같으면 목록을 다시 모으지 않는다.
         * @details 같은 결과로 바꾸거나 없는 출처를 지우면 오르지 않는다(인스펙터 편집이 프레임마다 다시 검증한다).
         */
        uint32 getRevision() const { return _revision.load( std::memory_order_acquire ); }
        /** @brief 바꾸기 · 지우기가 지금까지 훑은 결과 수입니다(개발 구성만 센다). 출처 하나를 바꿀 때 다른 출처의 결과를 보지 않는지 테스트가 본다. */
        const DevCounter& getScannedIssueCount() const { return _scannedIssueCount; }

    private:
        mutable mutex _mutex;
        /** @brief 출처마다의 결과입니다. 씬 언로드는 오브젝트마다 `removeSource` 를 부르므로 표 전체를 훑지 않게 출처로 찾는다. */
        unordered_map<uint64, vector<ValidationIssue>> _mapIssueBySource SW_GUARDED_BY( _mutex );
        uint32 _issueCount                                               SW_GUARDED_BY( _mutex ){ 0 };
        atomic<uint32>                                                   _revision{ 0 };
        DevCounter                                                       _scannedIssueCount;
    };
} // namespace sw
