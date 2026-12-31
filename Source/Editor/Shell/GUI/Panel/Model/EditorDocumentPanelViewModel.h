/**
 * @file EditorDocumentPanelViewModel.h
 * @brief 문서 패널 틀이 명령 층 · 작업 공간에 닿는 창구입니다 — 문서 만들기, 포커스, 열기 후보, 자동 저장 사본(ImGui 없음).
 * @details 문서 상태는 `EditorDocument` 가 들고 여기에는 상태가 없다. 자동 저장 사본은 명령 층(`EditorAutosaveSubsystem`)의 것이라 작업 공간 층의 문서가 부르지 못한다.
 *          에셋 문서와 상태 문서는 낼 파일 목록(`EditorDocumentFileText`)만 다르고 사본을 내고 지우는 길은 하나다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    class DiskPath;
} // namespace sw

namespace sw::editor
{
    class EditorAssetType;
    class EditorDocument;
    struct EditorAssetIndexEntry;
    struct EditorDocumentAutosaveEntry;

    /** @struct EditorDocumentFileText @brief 문서가 지금 저장하면 쓸 파일 하나입니다. */
    struct EditorDocumentFileText
    {
        string           _copyID; ///< 사본 id — 에셋 문서는 에셋 id, 상태 문서는 파일 id(`makeFileID`)
        optional<string> _text;   ///< 쓸 글. 비면 이번에는 낼 글이 없다(이미 쓴 사본은 둔다)
    };

    /** @struct EditorDocumentPanelViewModel @brief 파일 머리말 참고. */
    struct SW_EDITOR_API EditorDocumentPanelViewModel
    {
        using FilePredicate   = Delegate<bool( const DiskPath& )>;
        using FileTextHandler = Delegate<bool( const DiskPath&, const string& )>;

        /** @brief 설정한 되돌리기 한도로 빈 문서를 만듭니다. */
        static unique_ptr<EditorDocument> makeDocument();

        /** @brief 포커스 에셋(에셋 id)입니다. 셸이 없으면 빈 글입니다. */
        static string_view getFocusedPath();
        static void        setFocusedPath( string_view assetPath );
        /** @brief 종류가 @p type 이고 @p accept 가 받는 에셋을 에디터의 에셋 색인에서 모읍니다(디스크를 걷지 않는다). 색인의 첫 스캔 전이면 false 입니다. */
        [[nodiscard]] static bool tryCollectOpenCandidates( const EditorAssetType& type, const Delegate<bool( string_view )>& accept, vector<string>& outListPath );
        /**
         * @brief 색인 항목에서 종류가 @p type 이고 @p accept 가 받는 경로만 골라, 이름순 · 중복 없이 @p outListPath 에 씁니다(이전 내용은 지운다).
         * @details 후보의 경로가 ImGui ID 이기도 해서 같은 경로가 둘이면 한 줄만 눌린다. @p accept 는 패널의 `canAcceptDocumentPath` 이고 포커스 매칭과 같은 판정이다.
         */
        static void filterCandidates( const vector<EditorAssetIndexEntry>& listEntry, const EditorAssetType& type, const Delegate<bool( string_view )>& accept, vector<string>& outListPath );

        /** @brief 상태 문서가 저장할 파일 @p absolutePath 의 사본 id 입니다(`EditorDocumentAutosaveEntry::makeFileID`). */
        static string makeFileID( const DiskPath& absolutePath );
        /** @brief 문서 @p copyID 의 사본을 디스크에서 지웁니다. */
        static void removeCopy( string_view copyID );
        /** @brief @p document 가 쓴 사본 가운데 @p listFile 에 없는 것을 지웁니다. */
        static void removeStaleCopies( EditorDocument& document, const vector<EditorDocumentFileText>& listFile );
        /** @brief @p listFile 가운데 디스크의 사본과 글이 다른 것을 @p inoutListEntry 끝에 더하고, 더는 낼 것이 아닌 사본은 지웁니다. 하나라도 더했으면 true 입니다. */
        [[nodiscard]] static bool takeCopies( EditorDocument& document, vector<EditorDocumentFileText> listFile, vector<EditorDocumentAutosaveEntry>& inoutListEntry );
        /** @brief 에셋 문서 @p assetPath 의 복원 청이 있으면 사본 글을 @p outText 에 꺼내고 true 입니다. */
        [[nodiscard]] static bool takeRestoreText( string_view assetPath, string& outText );
        /**
         * @brief 상태 문서의 복원 청을 적용합니다. 청한 파일을 @p owns 가 자기 것이라고 하면 @p apply 로 넣고, 넣었으면 청을 꺼내고 true 입니다.
         * @details 넣지 못하면 청만 거둔다. 사본은 복구 창에 남고 프레임마다 다시 읽지 않는다.
         */
        [[nodiscard]] static bool applyPendingFileRestore( const utf8* pPanelTitle, const FilePredicate& owns, const FileTextHandler& apply );
    };
} // namespace sw::editor
