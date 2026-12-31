/**
 * @file CatalogFileSession.h
 * @brief 카탈로그 창에 열린 파일 하나의 상태입니다 — 문서, 저장 직전 글, 디스크 충돌, 검증 결과, 상태 줄(ImGui 없음).
 * @details 파일 읽기는 문서 모델 입구(`EditorDocumentModel::loadDocument`)가 하고, 읽지 못하면 열린 파일이 그대로다. 열린 파일의 에셋 id 는 문서 패널이 든다.
 *          창은 쓰기와 로더를 돌린 뒤 결과를 여기에 알린다. 그래서 "무엇이 언제 바뀌는가" 를 화면 없이 테스트한다.
 *          저장은 언리얼 · Godot 처럼 파일이 밖에서 바뀌었으면 말없이 덮어쓰지 않는다: 첫 저장은 알리고 멈추고, 같은 글에서 다시 저장하면 덮어쓴다(되돌리기 단추에 밖의 글이 남는다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Base/Commands/Asset/EditorAssetIndexJob.h"
#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogDocument.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// 카탈로그 창 왼쪽 목록입니다 — 파일을 종류 · 에셋 id 순으로 두고, 거르개에 맞는 파일을 종류별로 묶습니다(ImGui 없음).
namespace sw
{
    class DataInheritanceSource;
    class DiskPath;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    /** @class CatalogFileList @brief 파일 머리말을 참고하세요. */
    REFLECT( DevReflect )
    class CatalogFileList
    {
    public:
        /** @brief 목록의 파일 하나입니다. */
        struct Row
        {
            string _assetID{};
            string _typeLabel{};
        };

        /** @brief 거르개에 맞는 파일이 있는 종류 하나입니다. */
        struct Group
        {
            string         _typeLabel{};
            vector<uint32> _listRow{}; ///< 맞는 파일의 번호(`CatalogFileList::getRows`)
        };

        REFLECT_BODY( DevReflect );
        CatalogFileList();

        /** @brief 콘텐츠의 카탈로그 파일을 워커에서 다시 모읍니다(게임 스레드). 앞 목록은 새 것이 올 때까지 두고 `isReady` 는 false 가 됩니다. */
        void requestScan();
        /** @brief 워커가 낸 목록이 왔으면 넘겨받습니다. 창이 그리기마다 부른다. */
        void update();
        /** @brief 마지막으로 낸 훑기의 목록을 받았으면 true 입니다. 아니면 창은 "찾는 중" 을 그린다. */
        bool isReady() const { return _bReady == SW_TRUE; }
        /** @brief 목록을 통째로 바꿉니다. 종류 · 에셋 id 순으로 세웁니다. */
        void               setRows( vector<Row>&& listRow );
        const vector<Row>& getRows() const { return _listRow; }
        /**
         * @brief 거르개(에셋 id · 종류 이름, 대소문자 무시)에 맞는 파일을 종류별로 묶어 든 것을 돌려줍니다. 맞는 파일이 없는 종류는 넣지 않습니다.
         * @details 창이 그릴 때마다 부른다. 목록(`setRows`)이나 거르개가 바뀐 때만 다시 모은다 — 프레임마다 모으면 종류마다 줄 목록을 새로 할당했다.
         */
        const vector<Group>& updateGroups( string_view filter );

    private:
        /** @brief 워커 본문(`EditorBackgroundJob::start`)입니다. 파일을 분류하고 카탈로그 종류가 하나인 것만 줄로 만든다. */
        static optional<vector<Row>> scan( const EditorAssetScanInput& input, const StopToken& stopToken );

    private:
        vector<Row>                                            _listRow;
        vector<Group>                                          _listGroup;   ///< `_groupFilter` 로 거른 묶음
        string                                                 _groupFilter; ///< `_listGroup` 을 모은 거르개
        EditorBackgroundJob<EditorAssetScanInput, vector<Row>> _scanJob;
        PROPERTY( NoSave )
        uint32 _groupRebuildCount;
        uint8  _bGroupsStale : 1; ///< 목록이 바뀌어 거르개가 같아도 다시 모은다
        uint8  _bReady       : 1;
    };

    /** @brief 마지막 검증의 결과입니다. */
    ENUM()
    enum class CatalogValidationState : uint8
    {
        None = 0,
        Passed,
        Failed,
    };

    /** @brief 읽기 단계가 채우는 파일 하나입니다(`CatalogFileSession::readDocument`). */
    struct CatalogFileText
    {
        string _typeLabel{};
        string _text{};
    };

    /**
     * @class CatalogFileSession
     * @brief 파일 머리말을 참고하세요. 카탈로그 창 틀(`CatalogPanelBase`)이 여는 파일의 상태는 모두 이것 하나다 — 카탈로그 창은 직접, 도메인 창 · 어빌리티 창은 편집 모델
     *        (`CatalogDomainEditModel` · `AbilityCatalogEditModel`)이 든다. 확장 모듈이 쓰도록 내보낸다.
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API CatalogFileSession final : public EditorDocumentModel<CatalogFileText>
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 마지막 검증의 결과입니다(`CatalogValidationState`). */
        using ValidationState = CatalogValidationState;

        /**
         * @brief 문서의 되돌리기를 @p stack(카탈로그 창의 문서 스택)에 올립니다.
         * @param pInheritanceSource 항목 상속의 부모 파일을 읽는 곳입니다. 없으면 원문만 봅니다. 소유하지 않습니다.
         * @param readInteraction 문서의 편집 구간이 읽는 위젯 상호작용입니다(`CatalogDocument::InteractionDelegate`).
         */
        explicit CatalogFileSession( CommandStack& stack, DataInheritanceSource* pInheritanceSource = nullptr, CatalogDocument::InteractionDelegate readInteraction = {} );

        /** @brief 글 @p text 를 종류 @p typeLabel 의 파일로 엽니다. 깨진 원문도 글 상자로 고치게 열립니다(이유는 문서가 안다). 파일 읽기(`loadDocument`)가 넘겨받을 때 부른다. 두 글은 세션이 가져간다(값으로 받아 옮긴다). */
        void open( string typeLabel, string text );

        const string& getTypeLabel() const { return _typeLabel; }
        /** @brief 열린 파일의 종류를 @p typeLabel(등록된 종류 이름)로 정합니다. 종류가 정해진 편집 모델(`CatalogDomainEditModel`)이 경로로 가린 값 대신 자기 종류를 적는다. */
        void                   setTypeLabel( string_view typeLabel ) { _typeLabel = string( typeLabel ); }
        const CatalogDocument& getDocument() const { return _document; }
        CatalogDocument&       editDocument() { return _document; }
        /** @brief 문서 글(카탈로그 원문)입니다. */
        string captureText() const { return _document.getText(); }
        /** @brief 문서 글을 @p text 로 맞춥니다. 깨진 글도 글 상자로 고치게 받으므로 지지 않는다. 표 · 항목 다시 짓기는 문서의 적용 콜백이 한다. */
        [[nodiscard]] bool    applyText( string_view text );
        void                  setStatus( string_view status ) { _status = string( status ); }
        ValidationState       getValidationState() const { return _validationState; }
        const vector<string>& getWarnings() const { return _listWarning; }

        /**
         * @brief 이 파일의 글을 @p diskPath(에셋 @p assetID 의 디스크 자리. 풀지 못했으면 빈 값)에 쓰고, 썼으면 저장 지점 · "이전 파일" 을 맞춥니다(`onSaved`). 검증은 하지 않는다.
         * @details 덮기 전 디스크의 글이 "이전 파일" 이다(밖에서 바뀐 글을 모르고 덮어도 되쓸 수 있다). 깨진 원문 · 못 읽은 디스크 글 · 쓰기 실패는 쓰지 않고 까닭을 상태 줄에 두고 false 다
         *          (쓰기 문이 거절했으면 문이 이미 알려 상태 줄은 그대로다). 카탈로그 창 틀(`CatalogPanelBase::saveDocument` — 검증은 파생의 것)과 `saveDocument` 가 이 한 차례를 탄다.
         */
        [[nodiscard]] bool writeDocument( AssetWriter& writer, const optional<DiskPath>& diskPath, string_view assetID );
        /** @brief 이 파일의 글을 쓰고(`writeDocument`), 썼으면 이 종류의 실제 로더로 검증합니다(`validateSavedFile`). 쓰지 못했으면 false 입니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, const optional<DiskPath>& diskPath, string_view assetID );
        /** @brief 저장 직전 글이 지금 디스크와 달라 되돌릴 것이 있으면 true 입니다. */
        bool          canRestorePrevious() const { return _previousText != _document.getSavedText(); }
        const string& getPreviousText() const { return _previousText; }
        /** @brief "이전 파일" 을 디스크에 되쓴 뒤 부릅니다. 고치던 글은 Undo 로 돌아옵니다. */
        void onRestored();

        /**
         * @brief 편집 명령의 결과 @p bEdited 를 상태 줄 · 검증 결과에 남깁니다. 창이 편집 모델의 명령을 부른 뒤 그 결과를 넘긴다.
         * @details 넣었으면 앞 저장의 검증과 상태를 비운다(고친 글은 아직 검증하지 않았다). 넣지 못했으면 문서가 든 이유를 상태 줄로 옮긴다
         *          — 이유는 한 번만 보고한다. 움직일 것이 없던 다음 명령이 앞 거절의 이유를 다시 적지 않는다.
         */
        void reportEdit( bool bEdited );

        /** @brief 로더를 돌린 결과입니다. 읽혔고 경고가 없으면 통과입니다. 고치던 글이 있으면 상태 줄이 "저장된 파일을 봤다" 고 알립니다. */
        void onValidated( bool bLoaded, vector<string>&& listWarning );
        /**
         * @brief 저장한 파일 @p assetPath(에셋 id)를 이 파일 종류의 실제 로더로 읽어 결과를 남깁니다(`CatalogValidation::validate` → `onValidated`).
         * @details 종류가 등록돼 있지 않으면 상태 줄에 알리고 결과는 없음이다. 카탈로그 창의 저장 · Validate 와 도메인 창의 저장이 같은 판정을 쓴다.
         */
        void validateSavedFile( string_view assetPath );

    private:
        /** @brief 에셋 id @p path 의 글을 읽고 종류를 찾습니다. 읽지 못하면 `Invalid` 이고 열린 파일은 그대로다(앞 파일의 글을 이 파일에 저장하지 않는다). */
        expected<ReadResult, string> readDocument( string_view path, CatalogFileText& outStaged, string& outStatus ) const override;
        /** @brief 읽은 파일을 엽니다(`open`). */
        void applyDocument( string_view path, CatalogFileText&& staged, ReadResult result ) noexcept override;
        /** @brief 검증을 시작할 때 앞 결과를 비웁니다. */
        void clearValidation();
        /** @brief 쓰기에 성공한 뒤 부릅니다. 저장 직전 디스크의 글 @p replacedText 를 "이전 파일" 로 남깁니다. */
        FUNCTION( TestCallable )
        void onSaved( string replacedText );

    private:
        CatalogDocument        _document;
        DataInheritanceSource* _pInheritanceSource; ///< 항목 상속의 부모를 읽는 곳(창이 쥔다). 없으면 원문만 본다
        vector<string>         _listWarning;
        string                 _typeLabel;
        string                 _previousText;
        ValidationState        _validationState;
    };
} // namespace sw::editor
