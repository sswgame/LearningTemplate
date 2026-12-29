/**
 * @file EditorStatusViewModel.h
 * @brief 상태줄 항목(에셋 임포트 · 프로브 베이크)과 토스트 알림 View 의 ViewModel 입니다. ImGui 를 모릅니다.
 * @details 항목 View 는 세션 · 핫 리로드 헤더를 보지 않는다(`docs/agents/EditorUI.md` MVVM) — 값으로 모으고, 취소 · 탐색기 열기는 명령으로 보낸다. 하는 일이 없으면 모으기가 false 다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 핫 리로드 임포트가 덮을지 묻는 파일 한 줄입니다(확인 창의 목록). */
    struct EditorAssetOverwriteRow
    {
        string _sourcePath; ///< 다시 임포트할 원본(콘텐츠 루트 기준)
        string _targetPath; ///< 덮게 될 손 에셋의 디스크 경로
    };

    /** @brief 상태줄이 진행을 보이는 프로브 베이크 종류입니다(`EditorBakeSubsystem` 파생 하나씩). */
    ENUM()
    enum class EditorProbeBakeType : uint8
    {
        Light,
        Reflection,
    };

    /** @brief 상태줄 · 알림이 프레임 사이에 기억하는 값입니다. `EditorMainFrameSubsystem` 이 든다. */
    struct EditorStatusCache
    {
        uint64                          _overwriteGeneration{ 0 };     ///< `_listOverwriteRow` 를 지은 질문 목록의 세대
        vector<EditorAssetOverwriteRow> _listOverwriteRow{};           ///< 덮어쓰기 확인 창의 줄
        uint32                          _seenShaderFailureSerial{ 0 }; ///< 셰이더 재컴파일 알림이 본 실패 목록 번호(`ShaderRecompiler::getFailureSerial`)
        vector<string>                  _listShownShaderPath{};        ///< 지금 알림을 띄운 셰이더 파일
    };

    /**
     * @struct EditorStatusViewModel
     * @brief 상태줄 항목 · 알림이 보일 값과 명령입니다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    struct EditorStatusViewModel
    {
        REFLECT_BODY( DevReflect );
        /** @brief 워커에서 도는 에셋 임포트의 수입니다. */
        struct AssetImportStatus
        {
            uint32 _runningCount{ 0 };
            uint32 _queuedCount{ 0 };
        };

        /** @brief 프로브 베이크의 진행입니다. */
        struct ProbeBakeStatus
        {
            uint32  _done{ 0 };            ///< 굽기 시작한 대상 수(라이트 프로브는 지금 굽는 볼륨의 1 부터 번호와 같다)
            uint32  _total{ 0 };           ///< 모두 몇 개인지
            float32 _itemProgress{ 0.0f }; ///< 지금 항목의 진행(0..1, 라이트 프로브만)
        };

        /** @brief 임포트가 돌고 있으면 그 수를 @p outStatus 에 담고 true 입니다. */
        [[nodiscard]] static bool gatherAssetImport( AssetImportStatus& outStatus );
        /** @brief 핫 리로드 임포트가 덮을지 묻는 파일 줄입니다(언리얼 임포트의 덮어쓰기 확인). 묻는 것이 없으면 비어 있다. 질문 목록이 바뀔 때까지 같은 목록을 돌려준다. */
        [[nodiscard]] static const vector<EditorAssetOverwriteRow>& gatherAssetOverwrite();
        /** @brief 덮어쓰기 질문에 답합니다. @p bOverwrite 면 그 파일을 지우고 원본을 다시 임포트하고, 아니면 그대로 둔다(`AssetHotReloadSubsystem::answerOverwrite`). */
        static void answerAssetOverwrite( bool bOverwrite );
        /** @brief @p type 베이크가 돌고 있으면 진행을 @p outStatus 에 담고 true 입니다. */
        [[nodiscard]] static bool gatherProbeBake( EditorProbeBakeType type, ProbeBakeStatus& outStatus );
        /** @brief @p type 베이크를 취소합니다. 돌고 있지 않으면 아무것도 하지 않습니다. */
        static void cancelProbeBake( EditorProbeBakeType type );
        /** @brief 절대 경로 @p absolutePath 를 파일 탐색기에서 고릅니다(토스트의 Show in Explorer). 실패는 명령이 알린다. */
        static void showInFileExplorer( string_view absolutePath );
        /** @brief 셰이더 재컴파일 묶음을 다시 돌립니다(토스트의 Compile — Ctrl+F8 과 같은 길). 재컴파일기가 없으면 아무것도 하지 않습니다. */
        static void reloadShaders();
        /** @brief 열쇠 @p key 의 알림을 닫습니다(토스트의 Close). */
        static void dismissNotification( string_view key );
        /**
         * @brief 셰이더 재컴파일 묶음이 끝났으면 진 파일마다 알림을 띄우고, 고쳐져 이번 묶음에 없는 파일의 알림은 닫습니다. 프레임마다 알림 갱신 앞에서 부른다.
         * @details 막지 않는 알림이다 — 진 셰이더는 마지막 성공 판으로 계속 그린다(언리얼도 셰이더 재컴파일 실패는 막지 않고 알림 · 로그로 보이고 옛 셰이더를 쓴다).
         *          무인 실행(`CommandLine::isAutomatedRun`)은 띄우지 않는다.
         */
        static void syncShaderReloadNotifications();

        /** @brief 토스트에 싣는 컴파일러 글의 상한(바이트)입니다. */
        static constexpr size_t kMaxToastErrorBytes = 480;

    private:
        /**
         * @brief 컴파일러 글 @p errorMessage 를 토스트에 실을 길이(`kMaxToastErrorBytes`)로 자릅니다. 글자 한가운데에서 자르지 않는다(UTF-8 경계).
         * @details 바이트에서 바로 자르면 한글 경로 · 메시지의 마지막 글자가 깨진 바이트로 남아 토스트가 두부 글자를 그렸다. 전체 글은 로그에 있다(`ShaderRecompiler.ShaderReloadFailedEntry`).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static string_view clipToastError( string_view errorMessage );
    };
} // namespace sw::editor
