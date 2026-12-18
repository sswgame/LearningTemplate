/**
 * @file EditorReflectionProbeBakeSubsystem.h
 * @brief 반사 프로브 베이크를 에디터 프레임에 프로브 단위로 나눠 진행하는 세션입니다. 커맨드 `lighting.bakeReflectionProbes` 가 시작합니다.
 * @details 돌고 있는가 · 편집 잠금 · 멈출 이유(씬이 바뀜 / 플레이 시작 / 잠금을 지나친 편집) · 끝난 횟수 · 끝 알림은 라이트 프로브 세션과 같은 틀(`EditorBakeSubsystem`)이 맡는다.
 *          프레임마다 프로브 하나를 GPU 로 찍고(`ReflectionProbeBaker::captureProbes` - 면 여섯을 그려 읽기), 풀기(half → float) · 접기 · 거르기는
 *          에디터 백그라운드 잡(`EditorReflectionProbeFilterInput::filter`)에 맡긴다. 잡이 끝난 프레임에 파일을 쓰고 프로브에 넘긴 뒤 다음 프로브를 찍는다(잡은 한 번에 하나라 같은 잠금 안에서 차례가 지켜진다).
 *          파일 쓰기(`AssetWriter`)는 에디터 서비스를 찾으므로 이 스레드에서 한다. 그래서 취소 때 접는 중이던 프로브는 파일도 남기지 않는다. 앞서 넘긴 프로브는 취소해도 남는다.
 *          상태줄 항목(`EditorStatusBarItems.cpp`)이 진행과 Cancel 단추를 보인다.
 *          GPU 읽기는 렌더 스레드를 비우고 이 스레드가 컨텍스트를 잡는 길이라 다른 스레드로 옮기지 않는다. 접기 · 거르기(GGX 표본)를 이 프레임에서 하면 프로브마다 프레임이 멈춘다.
 *          결과 파일은 씬 파일 옆 `<씬 이름>.<오브젝트 이름(소문자)>.reflprobe` 이고 프로브의 `_probeDataPath` 에 적는다. 씬을 저장해야 경로가 남으므로 씬을 고친 것으로 표시한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/Commands/Scene/EditorBakeSubsystem.h"

namespace sw
{
    class Scene;
} // namespace sw

namespace sw::editor
{
    template <typename TInput, typename TResult>
    class EditorBackgroundJob;
    struct EditorReflectionProbeFilterInput;
    struct EditorReflectionProbeFilterResult;

    /**
     * @class EditorReflectionProbeBakeSubsystem
     * @brief 진행 중인 반사 프로브 베이크 하나입니다(파일 머리말). 에디터 서브시스템이라 컨텍스트와 함께 생기고 사라진다(`SW_EDITOR_SUBSYSTEM`).
     */
    class EditorReflectionProbeBakeSubsystem final : public EditorBakeSubsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "EditorReflectionProbeBakeSubsystem";
        const utf8*                  getSubsystemName() const override { return kSubsystemName; }

        EditorReflectionProbeBakeSubsystem();
        ~EditorReflectionProbeBakeSubsystem() override;

        /** @brief 이번 베이크의 프로브 수입니다. */
        uint32 getProbeCount() const { return getTargetCount(); }
        /** @brief 지금까지 처리한(구웠거나 실패한) 프로브 수입니다. */
        uint32 getDoneProbeCount() const { return getStartedTargetCount(); }

    private:
        void        collectTargets( GameObjectManager& manager, vector<uint64>& outListObjectID ) const override;
        const utf8* findStartBlocker() const override;
        void        bakeSlice( Scene& scene ) override;
        /** @brief 접기 잡의 요청을 버립니다(`EditorBackgroundJob::discard`). 취소한 베이크의 접기 결과가 다음 베이크에서 옛 경로에 쓰이고 엉뚱한 프로브에 넘겨지지 않게 한다. */
        void onFinish() override;

        /** @brief 다음 프로브 하나를 GPU 로 찍고 접기 잡을 냅니다. 실패하면 이유를 남깁니다(베이크는 다음 프로브로 계속한다). */
        void captureNextProbe( Scene& scene );
        /** @brief 끝난 접기 잡의 결과를 파일로 쓰고 프로브에 넘깁니다. 실패했거나 프로브가 사라졌으면 이유를 남깁니다. */
        void applyResult( EditorReflectionProbeFilterResult& result );

    private:
        unique_ptr<EditorBackgroundJob<EditorReflectionProbeFilterInput, EditorReflectionProbeFilterResult>> _pFilterJob; ///< 찍은 면의 풀기 · 접기 · 거르기(한 번에 하나)
    };
} // namespace sw::editor
