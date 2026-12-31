/**
 * @file LocalizationSheetEditModel.h
 * @brief 현지화 표의 편집 모델 — 프로젝트 목록 · 고른 프로젝트 · 레코드 표(키 더하기 · 지우기 · 걸러 보기), 레코드 되돌리기, 현지화 도구 실행, 읽기 · 저장. ImGui 를 모릅니다.
 * @details 표 하나가 여러 파일(원문 표들과 문화권마다의 번역 표)이라 게임 데이터 XML 과 읽기 · 되돌리기 · 저장이 다르다. `DataTableViewModel` 이 들고 저장과 미저장만 함께 묶는다
 *          (언리얼도 Localization Dashboard 의 표와 Data Table 에디터의 문서가 따로다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Commands/Asset/EditorAssetIndexJob.h"
#include "Editor/Base/Commands/Asset/LocalizationSheet.h"
#include "Editor/Base/Workspace/Selection/ListSelection.h"
#include "Editor/Base/Workspace/Undo/EditInteraction.h"

#include "Engine/Base/Module/EditorAPI.h"
#include "Engine/Text/Localization/LocalizationProject.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CommandStack;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;
    class EditorExternalToolJob;
    class EditorListFilter;
    class UndoRecorder;

    /** @brief 현지화 표에서 어떤 행을 볼지입니다. */
    ENUM()
    enum class LocalizationRowFilter : uint8
    {
        All = 0,   ///< 모든 행
        NeedsWork, ///< 할 일이 남은 행만(`LocalizationRecord::needsWork`) — 언리얼 번역 편집기의 Untranslated · Needs Review 탭 자리
    };

    /** @brief 문화권 하나의 상태별 번역 수입니다. */
    struct LocalizationCultureProgress
    {
        EnumArray<TranslationState, uint32> _arrStateCount{};
    };

    /**
     * @class LocalizationSheetEditModel
     * @brief 현지화 프로젝트 하나의 표와 그 편집 명령입니다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    class LocalizationSheetEditModel final
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @param stack 레코드 단계가 쌓일 스택입니다(문서 패널의 스택). 모델보다 오래 산다.
         * @param readInteraction `flushRecordEdit` 가 쥔 레코드 편집을 올릴지 정할 때 읽는 위젯 상호작용입니다. 창은 `EditorWidgets::getEditInteraction` 을 건다.
         */
        LocalizationSheetEditModel( CommandStack& stack, Delegate<EditInteraction()> readInteraction );
        ~LocalizationSheetEditModel();
        LocalizationSheetEditModel( const LocalizationSheetEditModel& )            = delete;
        LocalizationSheetEditModel& operator=( const LocalizationSheetEditModel& ) = delete;

        /** @brief 도구와 읽기 잡의 결과를 받고, 아직 읽지 않았으면 읽기를 겁니다. 창이 그리기마다 부릅니다. 받은 표의 기준(워커가 읽기 바로 앞에 쟀다)을 @p writer 에 적습니다. */
        void pollBackgroundJobs( AssetWriter& writer );
        /** @brief 고친 것이 있으면 `save` 가 쓸 파일(프로젝트의 표들, 디스크 경로)을 더합니다. */
        void collectFilesToSave( vector<DiskPath>& outListPath ) const;
        /** @brief 고친 현지화 표를 디스크의 내용으로 되돌리고 그 내용을 @p writer 의 기준으로 삼습니다. */
        void revert( AssetWriter& writer );
        bool isDirty() const { return _bDirty; }

        bool                  isLoaded() const { return _bLoaded; }
        const vector<string>& getProjects() const { return _listProject; }
        int32                 getSelectedProjectIndex() const { return _selectedProjectIndex.get(); }
        /** @brief 프로젝트 @p projectIndex 로 바꾸고 다시 읽습니다. 고친 것이 남았으면(잃지 않게) 바꾸지 않습니다. */
        void selectProject( size_t projectIndex );

        // ------------------------------------------------------------------------------
        // 현지화 되돌리기 — 레코드 하나의 전 · 후가 문서 스택의 한 단계다. 프로젝트를 바꾸거나 다시 읽으면 이 기록의 단계를 뺀다.
        // ------------------------------------------------------------------------------
        /** @brief 칸이 활성이 됐습니다. 앞 칸에서 쥔 편집이 있으면 먼저 한 단계로 올리고, 이 레코드의 지금 값을 편집 전 값으로 쥔다(칸을 고치기 전에 부른다). */
        void beginRecordEdit( const LocalizationRecord& record );
        /** @brief 위젯이 풀렸으면 쥔 레코드 편집을 한 단계로 올립니다. 패널이 그리기마다 부릅니다. */
        void flushRecordEdit();

        // ------------------------------------------------------------------------------
        // 현지화 도구 — App 의 헤드리스 작업(`--gather-text` · `--check-text` · `--export-po` · `--import-po`)을 프로세스로 띄운다(소스 트리 전체를 읽어 UI 를 멈춘다).
        // ------------------------------------------------------------------------------
        /** @brief 도구 종류입니다. 헤드리스 진입점(`EditorAPI::runLocalizationTask`)과 같은 네 작업이라 그 열거형을 쓴다. */
        using LocalizationTool = EditorLocalizationTask;
        /** @brief 도구가 끝났을 때 표를 어떻게 할지입니다(`computeReloadResult`). */
        ENUM()
        enum class LocalizationReloadResult : uint8
        {
            Keep,     ///< 도구가 표 파일을 고치지 않았다
            Reload,   ///< 도구가 고친 표 파일을 다시 읽는다
            Conflict, ///< 도구가 표 파일을 고쳤는데 화면 표에도 저장하지 않은 편집이 있다(도는 동안의 되돌리기 · 다시 실행) — 다시 읽지 않고 알린다
        };
        /** @brief 도구를 띄웁니다. 도는 중이거나 저장하지 않은 편집이 있거나 프로젝트가 없으면 false 입니다(도구가 파일을 고쳐 편집과 부딪힌다). @p cultureIndex 는 `ImportPo` 만 본다. */
        bool startTool( LocalizationTool tool, size_t cultureIndex );
        /** @brief 도구를 띄울 수 있으면 true 입니다. */
        [[nodiscard]] bool canStartTool() const;
        /** @brief 도구가 도는 중이면 true 입니다. 그동안 표는 읽기 전용이다 — 키 더하기 · 지우기 · 저장은 거절하고 창은 표를 끈다(도구가 쓰는 파일과 부딪힌다). */
        [[nodiscard]] bool isToolRunning() const;
        /** @brief 마지막 도구의 결과 한 줄입니다. 돌린 적이 없으면 비어 있습니다. */
        const string& getToolStatus() const { return _toolStatus; }
        /** @brief 문화권마다 상태별 번역 수를 레코드 한 번 훑어 @p outListProgress 에 채웁니다(머리의 진행도 줄 · 문화권 순). 표가 바뀐 프레임(`getSheetRevision`)에만 부른다. */
        void collectCultureProgress( vector<LocalizationCultureProgress>& outListProgress ) const;

        /** @brief 레코드 표입니다. 칸을 고친 쪽은 `markSourceEdited` · `markTranslationEdited` 를 부릅니다. */
        LocalizationSheet&       editSheet() { return _sheet; }
        const LocalizationSheet& getSheet() const { return _sheet; }
        /**
         * @brief 표의 글 · 상태 · 줄 수가 바뀔 때마다 오르는 판 번호입니다(0 은 쓰지 않는다 — 캐시가 "아직 안 셌다" 로 쓴다).
         * @details 진행도 · 보이는 줄은 표 전체를 훑어 구하니 패널은 이 번호와 검색어가 같은 프레임에 다시 구하지 않는다. `editSheet` 로 글을 고친 쪽은 `mark…` 를 불러 번호를 올린다.
         */
        uint32 getSheetRevision() const { return _sheetRevision; }
        /** @brief 원문을 고친 뒤 부릅니다. 있던 번역은 낡은 것이 됩니다(저장하고 다시 읽은 뒤의 상태와 같게 바로 보인다). */
        void markSourceEdited( LocalizationRecord& record );
        /** @brief 번역 칸을 고친 뒤 부릅니다. 지금 원문의 번역이 되고(저장이 해시를 받고 검토 표시를 걷는다), 비었으면 없음입니다. */
        void markTranslationEdited( LocalizationRecord& record, size_t cultureIndex );
        /** @brief 글을 고치지 않고 낡음 · 검토 표시를 걷습니다. 원문이 바뀌었어도 번역이 그대로 맞을 때입니다. 낡음 · 검토가 아니면 아무 일도 하지 않습니다. */
        void confirmTranslation( LocalizationRecord& record, size_t cultureIndex );
        /**
         * @brief 키 @p key 의 빈 레코드를 더합니다(Add Key 단추). 키가 비었거나 테이블이 없거나 이미 있거나 도구가 도는 중이면 더하지 않습니다.
         * @return 더했으면 true 입니다(입력란을 비운다).
         */
        [[nodiscard]] bool addKey( string_view key );
        /** @brief 레코드 @p recordIndex 를 지우고 그 키를 지운 키로 남깁니다(저장이 테이블에서 뺀다). */
        void deleteRecord( size_t recordIndex );
        /** @brief 필터를 지난 레코드 순번을 모읍니다(@p outListVisibleIndex 는 호출한 쪽이 재사용하는 버퍼). */
        void collectVisibleRecords( const EditorListFilter& filter, vector<size_t>& outListVisibleIndex, LocalizationRowFilter rowFilter = LocalizationRowFilter::All ) const;
        /** @brief 고친 것을 버리고 다음 `pollBackgroundJobs` 가 프로젝트를 다시 읽게 합니다(Reload 단추). 다 읽을 때까지 표는 비어 있어 앞 프로젝트에 키를 더할 수 없습니다. */
        void reload();
        /** @brief 고친 것이 있으면 로컬라이즈 프로젝트를 저장합니다. 도구가 도는 중이면 쓰지 않는다. 하나라도 쓰지 못했으면 dirty 를 지우지 않는다 — 저장 확인이 다시 묻는다. */
        void save( AssetWriter& writer );

    private:
        /** @brief 프로젝트 목록을 바꿉니다. 고른 번호가 목록 밖이면 0 번으로 돌아갑니다. */
        FUNCTION( TestCallable )
        void setProjects( vector<string> listProject );
        /**
         * @brief 백그라운드 읽기의 결과 @p sheet 를 받습니다. 받았으면 true 입니다.
         * @param requestedProjectIndex 그 읽기를 건 때의 프로젝트 번호입니다. 그 사이 다른 프로젝트를 골랐으면 버린다 — 받으면 콤보는 새 프로젝트인데 표는 앞 프로젝트이고, 저장도 앞 프로젝트로 간다.
         *        고친 것이 남았어도 버린다.
         */
        FUNCTION( TestCallable )
        bool acceptLoadedSheet( int32 requestedProjectIndex, LocalizationSheet&& sheet );
        /** @brief 도구 @p tool 이 끝났을 때 할 일입니다. @p bDirty 는 그때 화면 표에 저장하지 않은 편집이 있는지입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static LocalizationReloadResult computeReloadResult( LocalizationTool tool, bool bDirty );

    private:
        /** @brief 레코드 @p key 의 전(@p before, 없으면 더한 키) · 후(@p after, 없으면 지운 키)를 한 단계로 올립니다. */
        void pushRecordStep( string_view label, const optional<LocalizationRecord>& before, const optional<LocalizationRecord>& after, size_t recordIndex );
        /** @brief 쥔 레코드 편집을 위젯 상태와 무관하게 끝냅니다. 고친 것이 있으면 한 단계로 올리고 쥔 값을 비운다. */
        void commitPendingRecordEdit();
        /** @brief 레코드 @p key 를 @p pRecord 로 둡니다(없으면 지운다). @p recordIndex 는 다시 넣을 자리다. */
        void applyRecord( const string& key, const shared_ptr<const LocalizationRecord>& pRecord, size_t recordIndex );
        /** @brief 키 @p key 의 자리입니다. 없으면 비어 있습니다. */
        optional<size_t> findRecordIndex( string_view key ) const;
        /** @brief 표가 바뀌었음을 알립니다(`getSheetRevision` 이 오른다). 표를 바꾸는 이 클래스의 길이 모두 부른다. */
        void markSheetChanged() { ++_sheetRevision; }
        /** @brief 현지화 되돌리기 기록과 쥔 편집을 버립니다(표를 새로 읽을 때). */
        void clearHistory();
        /** @brief 끝난 도구의 결과를 받아 상태 줄을 적고, 파일을 고친 도구면 표를 다시 읽습니다. */
        void collectToolResult();

    private:
        unique_ptr<UndoRecorder>                                             _pHistory;
        unique_ptr<EditorExternalToolJob>                                    _pToolJob;
        optional<LocalizationRecord>                                         _pendingRecord;      ///< 칸이 활성이 될 때의 값(편집 전)
        string                                                               _pendingRecordLabel; ///< 쥔 편집의 되돌리기 이름(비면 아직 고치지 않았다)
        Delegate<EditInteraction()>                                          _readInteraction;    ///< 생성자의 @p readInteraction
        string                                                               _toolStatus;
        LocalizationSheet                                                    _sheet;
        vector<string>                                                       _listProject;
        EditorBackgroundJob<LocalizationLoadRequest, LocalizationLoadResult> _sheetJob; ///< 프로젝트 목록 · 기준 · 표 읽기(워커, `EditorLocalizationCommands::loadLocalizationJob`)
        ListSelection                                                        _selectedProjectIndex;
        uint32                                                               _sheetRevision; ///< `getSheetRevision`
        LocalizationTool                                                     _runningTool;
        uint8                                                                _bLoaded : 1;
        uint8                                                                _bDirty  : 1;
    };
} // namespace sw::editor
