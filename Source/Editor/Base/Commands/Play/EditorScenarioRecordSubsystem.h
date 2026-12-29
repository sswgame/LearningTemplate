/**
 * @file EditorScenarioRecordSubsystem.h
 * @brief 시나리오 녹화(실행 중 입력을 `.scenario.xml` 로)의 주인 서브시스템입니다. 개발 명령 `scenario.record` · Edit 메뉴 커맨드 · 프레임 단계가 이것을 부릅니다.
 * @details 서브시스템은 내려갈 때(`shutdownSubsystem`) · 되돌릴 때(`resetToFreshEditor`) 녹화 중이면 써서 끝낸다. 값만 지우면 녹화 중이던 입력이 파일 없이 버려진다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimeSeconds.h"

#include "Editor/Base/EditorSubsystem.h"

namespace sw
{
    class DevCommandReply;
    class InputSubsystem;
    class ScenarioRecorder;
    struct DevCommandFailure;
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorScenarioRecordSubsystem
     * @brief 녹화 하나(녹화기와 쓸 경로)입니다. 출력 경로는 `Automation/` 아래의 상대 경로(`.scenario.xml`)다(`ScenarioRecorder::isAllowedOutputPath`).
     */
    class EditorScenarioRecordSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "EditorScenarioRecordSubsystem", MemoryTag::Editor );

        EditorScenarioRecordSubsystem();
        ~EditorScenarioRecordSubsystem() override;
        EditorScenarioRecordSubsystem( const EditorScenarioRecordSubsystem& )            = delete;
        EditorScenarioRecordSubsystem& operator=( const EditorScenarioRecordSubsystem& ) = delete;

        /** @brief 녹화 중이면 써서 끝냅니다(쓰지 못하면 경고). */
        void resetToFreshEditor() override { finishOnExit(); }
        /** @brief 녹화 중이면 써서 끝냅니다(쓰지 못하면 경고). */
        void shutdownSubsystem() override { finishOnExit(); }

        /** @brief @p outputPath 로 녹화를 시작합니다. 이미 녹화 중이면(앞 녹화를 버리지 않는다) · 허락되지 않은 경로면 그 이유입니다. */
        [[nodiscard]] expected<void> start( string_view outputPath );
        /** @brief 녹화를 멈추고 파일로 씁니다. 쓴 요약 글이고, 녹화 중이 아니거나 쓰지 못하면 그 이유입니다. */
        [[nodiscard]] expected<DevCommandReply, DevCommandFailure> stop();
        /** @brief 프레임 단계 — 녹화 중이면 이번 입력 프레임의 이벤트를 넘깁니다. */
        void update( const InputSubsystem& input, RealSeconds deltaTime );

        bool          isRecording() const;
        const string& getOutputPath() const { return _outputPath; }

    private:
        void finishOnExit();

    private:
        unique_ptr<ScenarioRecorder> _pRecorder;
        string                       _outputPath; ///< 녹화가 끝나면 쓸 경로(`Automation/…` 글)
    };
} // namespace sw::editor
