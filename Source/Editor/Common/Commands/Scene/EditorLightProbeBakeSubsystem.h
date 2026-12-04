/**
 * @file EditorLightProbeBakeSubsystem.h
 * @brief 라이트 프로브 베이크를 에디터 프레임에 나눠 진행하는 세션입니다. 커맨드 `lighting.bakeProbes` 가 시작합니다.
 * @details 요청 · 시작 · 멈춤 · 끝 알림은 반사 프로브 세션과 같은 틀(`EditorBakeSubsystem`)이 맡는다. 이 세션은 프레임마다 정해진 시간(`EditorBakeSession::kFrameBudget`) 안에서
 *          프로브를 베이크하고(`LightProbeBakeJob::step`), 상태줄 항목(`EditorStatusBarItems.cpp`)이 진행과 Cancel 단추를 보인다. 에디터는 베이크하는 동안 멈추지 않는다.
 *          레이는 볼륨마다 씬의 정적 콜라이더로 새로 세운 가림 씬(`_pOccluders`, `LightProbeBakeInput::collectInput`)에 쏜다. 편집 중에는 플레이 물리 씬이 없다.
 *          베이크하는 동안 씬 편집을 막는다(`EditorPlaySessionSubsystem::holdSceneEdits` — 인스펙터 · 기즈모 · Undo 가 잠긴다). 베이크하는 볼륨과 결과를 받을 오브젝트가 그대로여야 하고,
 *          세운 뒤의 편집은 가림 씬에 들지 않기 때문이다. 가림 씬은 베이크의 사본이라 게임 스레드가 갱신하지 않는다(작업 스레드로 옮기는 일은 남음).
 *          볼륨마다 끝나면 파일을 쓰고 볼륨에 넘긴다(앞서 끝난 볼륨은 취소해도 남는다).
 *          결과 파일은 씬 파일 옆 `<씬 이름>.<오브젝트 이름(소문자)>.probes` 이고 볼륨의 `_probeDataPath` 에 적는다. 씬을 저장해야 경로가 남으므로 씬을 고친 것으로 표시한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Editor/Common/Commands/Scene/EditorBakeSubsystem.h"
#include "Editor/Common/Commands/Scene/LightProbeBakeInput.h"

namespace sw
{
    class Scene;
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorLightProbeBakeSubsystem
     * @brief 진행 중인 베이크 하나입니다(파일 머리말). 에디터 서브시스템이라 컨텍스트와 함께 생기고 사라진다(`SW_EDITOR_SUBSYSTEM`).
     */
    class EditorLightProbeBakeSubsystem final : public EditorBakeSubsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "EditorLightProbeBakeSubsystem";
        const utf8*                  getSubsystemName() const override { return kSubsystemName; }

        EditorLightProbeBakeSubsystem();

        /** @brief 이번 베이크의 볼륨 수입니다. */
        uint32 getVolumeCount() const { return getTargetCount(); }
        /** @brief 지금 베이크하는 볼륨의 번호(0 부터)입니다. */
        uint32 getVolumeIndex() const { return getStartedTargetCount() > 0 ? getStartedTargetCount() - 1 : 0; }
        /** @brief 지금 베이크하는 볼륨의 진행(0 ~ 1)입니다. */
        float32 getVolumeProgress() const;

    private:
        void collectTargets( GameObjectManager& manager, vector<uint64>& outListObjectID ) const override;
        void bakeSlice( Scene& scene ) override;
        void onFinish() override;

        /** @brief 다음 볼륨을 찾아 작업을 시작합니다. 볼륨이 사라졌거나 입력이 모자라면 오류를 남기고 false 입니다. 남은 볼륨이 없으면 끝냅니다. */
        bool beginNextVolume( const Scene& scene );
        /** @brief 다 베이크한 볼륨을 파일로 쓰고 볼륨에 넘깁니다. */
        void completeVolume( const Scene& scene );

    private:
        unique_ptr<IPhysicsScene3D> _pOccluders; ///< 베이크하는 볼륨의 가림 씬 — `_job` 이 빌리므로 `_job` 보다 앞에 둔다(뒤에 사라진다)
        LightProbeBakeJob           _job;
        uint64                      _volumeObjectID; ///< 굽는 볼륨의 오브젝트
        uint8                       _bJobActive : 1;
    };
} // namespace sw::editor
