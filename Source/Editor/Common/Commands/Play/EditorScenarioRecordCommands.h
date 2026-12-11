/**
 * @file EditorScenarioRecordCommands.h
 * @brief 시나리오 녹화(실행 중 입력을 `.scenario.xml` 로)의 주인 서브시스템입니다. 개발 명령 `scenario.record` · Edit 메뉴 커맨드 · 프레임 단계가 이것을 부릅니다.
 * @details 녹화 상태는 에디터 상태 저장소가 아니라 서브시스템이 든다. 저장소 값은 에디터가 내려가거나 자동화가 되돌릴 때 말없이 사라져, 녹화 중이던 입력이 파일 없이 버려졌다.
 *          서브시스템은 내려갈 때(`shutdownSubsystem`) · 되돌릴 때(`resetToFreshEditor`) 녹화 중이면 써서 끝낸다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimeSeconds.h"

#include "Editor/Common/EditorSubsystem.h"

namespace sw
{
    class InputSubsystem;
    class ScenarioRecorder;
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorScenarioRecordSubsystem
     * @brief 녹화 하나(녹화기와 쓸 경로)입니다. 출력 경로는 `Saved/Automation/` 아래의 상대 경로(`.scenario.xml`)다(`ScenarioRecorder::isAllowedOutputPath`).
     */
    class EditorScenarioRecordSubsystem final : public EditorSubsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "EditorScenarioRecordSubsystem";
        const utf8*                  getSubsystemName() const override { return kSubsystemName; }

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
        [[nodiscard]] expected<string> stop();
        /** @brief 프레임 단계 — 녹화 중이면 이번 입력 프레임의 이벤트를 넘깁니다. */
        void update( const InputSubsystem& input, RealSeconds deltaTime );

        bool          isRecording() const;
        const string& getOutputPath() const { return _outputPath; }

        /**
         * @brief 메뉴 커맨드가 쓰는 출력 경로 `Saved/Automation/Recorded/recorded-<번호>.scenario.xml` 입니다. 번호는 아직 파일이 없는 가장 작은 것이다.
         * @details 고정 이름이면 앞 녹화를 덮었다. 언리얼 스크린숏(`ScreenShot00000`)처럼 번호를 붙인다. 번호가 다 찼으면 빈 글이다.
         */
        [[nodiscard]] static string makeDefaultOutputPath();

    private:
        void finishOnExit();

    private:
        unique_ptr<ScenarioRecorder> _pRecorder;
        string                       _outputPath; ///< 녹화가 끝나면 쓸 경로(`Saved/Automation/…` 글)
    };
} // namespace sw::editor
