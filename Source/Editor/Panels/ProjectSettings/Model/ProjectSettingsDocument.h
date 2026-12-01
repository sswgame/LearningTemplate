/**
 * @file ProjectSettingsDocument.h
 * @brief 프로젝트 설정 파일 하나(또는 XML 파일 안의 설정 요소 하나)의 편집 상태입니다. 리플렉션 인스턴스를 들고, 기본값과 다른 키만 씁니다(ImGui 없음, EditorTest 가 본다).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Common/Workspace/Undo/EditInteraction.h"
#include "Editor/Common/Workspace/Undo/EditorDocumentState.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Reflection/ReflectedInstance.h"

namespace sw
{
    struct TypeInfo;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;
    class DocumentEditRecorder;
    class DocumentEditSpan;
    struct DocumentEdit;
    enum class AssetWriteResult : uint8;

    /**
     * @class ProjectSettingsDocument
     * @brief 설정 타입 하나의 현재 값과 기본값 인스턴스를 만들어 두고, 파일과 주고받습니다.
     * @details 인스턴스는 타입의 기본 생성자(`$ctor`)로 만든다 — 설정 타입마다 템플릿 코드를 두지 않고 색인이 알려 주는 이름만으로 연다.
     *          파일에는 기본값과 다른 값만 적는다(언리얼 `Default*.ini` 와 같다). 기본값을 다시 적은 줄은 코드의 기본값을 바꿔도 따라가지 않는 옛 값이 된다.
     *          읽기는 `ConfigSubsystem::readConfigJSON` 으로 엄격하게 하므로 모르는 키나 범위 밖 값이 있는 파일은 `Invalid` 이고, 그동안 저장을 막는다.
     *          요소 모드(`open` 의 요소 이름)는 XML 파일 안의 요소 하나(팩 `gamesettings.xml` 의 `<Engine>`)만 읽고 쓴다(`ConfigSubsystem::readConfigXMLElement`).
     *          저장은 그 요소의 글만 바꾸고 파일의 나머지(다른 요소 · 주석)는 그대로 둔다. 요소 안의 주석은 저장하면 사라진다.
     *          되돌리기와 미저장은 이 문서의 `EditorDocumentState` 가 든다. 창의 페이지가 스택 하나를 같이 써도 미저장은 페이지마다 편집 단계 번호로 가른다
     *          (언리얼이 트랜잭션 버퍼 하나에 `UPackage::IsDirty` 를 패키지마다 두는 것과 같다).
     */
    class ProjectSettingsDocument
    {
    public:
        /** @brief 지금 위젯을 끄는 중인지 답합니다. 창은 `EditorWidgets::getEditInteraction` 을, 테스트는 자기 값을 건다. */
        using InteractionDelegate = Delegate<EditInteraction()>;

        /**
         * @brief 되돌리기 명령을 @p stack(창 문서의 스택)에 올립니다. 스택은 이 문서보다 오래 산다.
         * @param readInteraction 편집 알림 · `flushEdit` 가 구간을 쥘지 정할 때 읽습니다(`EditorStateTextHistory` 와 같은 자리).
         */
        ProjectSettingsDocument( CommandStack& stack, InteractionDelegate readInteraction );
        ~ProjectSettingsDocument();
        ProjectSettingsDocument( const ProjectSettingsDocument& )            = delete;
        ProjectSettingsDocument& operator=( const ProjectSettingsDocument& ) = delete;

        /**
         * @brief @p type 의 인스턴스를 만들고 @p absolutePath 의 파일 값을 입힙니다. @p elementName 이 있으면 그 XML 파일 안의 그 요소 값입니다.
         * @return `Loaded` 면 파일 값을 입혔고, `Missing` 이면 파일(요소 모드는 요소)이 없어 기본값입니다. `Invalid` 면 파일이 틀렸거나 타입에 기본 생성자가 없어 열지 못했습니다.
         *         `Invalid` 일 때도 가능하면 기본값 인스턴스를 보관하고 있어, 창이 오류를 보이며 Reset 으로 고칠 수 있습니다.
         */
        [[nodiscard]] ReadResult open( const TypeInfo& type, const DiskPath& absolutePath, string_view elementName = {} );
        /** @brief 인스턴스를 해제합니다. */
        void shutdown();

        /** @brief 파일을 다시 읽어 현재 값을 덮습니다(편집을 버린다). 결과는 `open` 과 같습니다. */
        [[nodiscard]] ReadResult revert();
        /** @brief 현재 값을 모두 기본값으로 되돌리고 되돌리기 한 단계로 올립니다(파일은 그대로 — 저장해야 쓴다). 바탕 층은 파일을 다시 읽는다(`revert`). 기본값 인스턴스가 없으면 아무것도 하지 않습니다. */
        void resetToDefault();
        /**
         * @brief Model 이 값을 고친 뒤 알리는 창구입니다(`DocumentEditRecorder::edit` · `notifyEdited`). 에셋 문서 · 상태 패널 Model 과 같은 입구다.
         * @details 저장 방식은 이 문서가 정한다. 전 · 후는 값 전체의 글(`captureText`)이고, 글은 끄는 구간의 시작과 끝에만 만든다(`DocumentEditSpan`). 글이 같으면 단계를 올리지 않는다.
         */
        const DocumentEditRecorder& getEditRecorder() const { return *_pEditRecorder; }
        /** @brief 그리드가 현재 값을 고쳤습니다(@p label 은 되돌리기 이름). View 는 창구 헤더를 볼 수 없어 이 함수로 `getEditRecorder().notifyEdited` 에 닿는다. */
        void recordEdited( string_view label );
        /** @brief 쥔 구간이 있고 위젯이 풀렸으면 한 단계로 올립니다. 창이 그리기마다 부른다. */
        void flushEdit();
        /** @brief 되돌리기 · 다시 하기가 값을 넣은 뒤 부를 일 @p onApplied 를 겁니다(창의 미저장 표시). 하나만 건다. */
        void registerUndoApplied( Delegate<void()> onApplied ) { _onUndoApplied = std::move( onApplied ); }
        /**
         * @brief 기본값과 다른 키만 파일에 씁니다. 읽지 못한 파일(`Invalid`)을 덮어쓰지 않도록, 그 상태에서는 false 입니다.
         * @details 저장하면 지금 편집 단계가 저장 지점이 되어 `isUnsaved` 가 false 가 된다. 요소 모드는 그 요소만 바꾸고(없으면 루트 맨 앞에 넣는다),
         *          파일이 없거나 쓴 글을 다시 읽어 같은 값이 아니거나 필수 필드가 빠졌으면 쓰지 않고 false 다.
         */
        [[nodiscard]] bool saveDocument( AssetWriter& writer );

        /** @brief 열려 있으면 true 입니다(인스턴스가 있다). */
        [[nodiscard]] bool isOpen() const { return _current.isValid(); }
        /** @brief 이 문서의 편집 단계가 저장 지점(읽거나 저장한 때)과 다르거나 쥔 편집 구간이 있으면 true 입니다. 같은 값으로 고쳐 써도 편집 한 번은 미저장이다. */
        [[nodiscard]] bool isUnsaved() const;
        /** @brief 읽지 못해(`Invalid`) 저장을 막고 있으면 true 입니다. */
        [[nodiscard]] bool isLoadFailed() const { return _readResult == ReadResult::Invalid; }
        /** @brief 파일이 디스크에 있으면 true 입니다(없으면 기본값으로 시작했고 저장하면 만들어진다). */
        [[nodiscard]] bool hasFile() const { return _readResult == ReadResult::Read; }

        /** @brief 지금 값에서 기본값과 다른 말단 키의 수입니다(구조체 필드는 안으로 들어가 센다). */
        [[nodiscard]] uint32 countNonDefaultKeys() const;
        /** @brief 파일에 쓸 글 — 기본값과 다른 키만 가진 JSON(들여쓰기 4)이고, 요소 모드는 그 요소의 XML 입니다. 열려 있지 않으면 빈 글입니다. */
        [[nodiscard]] string makeDifferenceText() const;
        /**
         * @brief `makeDifferenceText` 와 같은 글을 만들되 못 만들면 그 이유를 돌려줍니다. 파일에 쓰는 길은 이것만 씁니다 — 빈 글을 "성공한 빈 설정" 으로 쓰면
         *        설정 파일이 비워집니다.
         */
        [[nodiscard]] expected<string> tryMakeDifferenceText() const;
        /** @brief `tryMakeDifferenceText` 의 글 @p differenceText 를 저장하지 않은 값으로 입힙니다(자동 저장 사본 복원). 읽지 못하면 false 이고 값은 그대로입니다. */
        [[nodiscard]] bool restoreDifferenceText( string_view differenceText );
        /** @brief 요소 모드(XML 파일 안의 설정 요소 하나)면 true 입니다. */
        [[nodiscard]] bool isElementMode() const { return _elementName.empty() == false; }
        /** @brief 타입이 바탕 층(`REFLECT( Meta = "ConfigBaseLayer" )` — 값이 파일에만 있다)이면 true 입니다. 그때 저장은 모든 키를 쓰고 되돌리기는 파일 값입니다. */
        [[nodiscard]] bool isBaseLayer() const;

        /** @brief 되돌리기 단계가 쥘 지금 값 전체의 글입니다(차이 글이 아니다 — 필수 칸이 기본값인 중간 상태도 그대로 담는다). 열려 있지 않으면 빈 글입니다. */
        [[nodiscard]] string captureText() const;
        /** @brief `captureText` 의 글 @p text 를 현재 값으로 둡니다. 읽지 못하면 현재 값을 두고 false 입니다. 기록하지 않는다. 편집으로 남기려면 `recordEdited` 를 부른다. */
        [[nodiscard]] bool applyText( string_view text );

        static constexpr const utf8* kBaseLayerMeta = "ConfigBaseLayer"; ///< 바탕 층 표시 메타

        /** @brief 편집할 현재 값입니다. 그리드가 직접 고친다. 열려 있지 않으면 nullptr 입니다. */
        void* getInstance() { return _current.get(); }
        /** @brief 기본값 인스턴스입니다. 없으면 nullptr 입니다. */
        const void*     getDefaultInstance() const { return _default.get(); }
        const TypeInfo* getType() const { return _pType; }
        const string&   getPath() const { return _path.str(); }

    private:
        /** @brief 파일 글 @p fileText 를 @p pInstance 에 엄격하게 읽습니다(JSON 은 파일 전체, 요소 모드는 그 요소). 요소가 없으면 `Missing` 입니다. */
        [[nodiscard]] ReadResult       readInto( void* pInstance, string_view fileText ) const;
        [[nodiscard]] expected<string> makeDifferenceJSON() const;
        [[nodiscard]] expected<string> makeDifferenceElement() const;
        /** @brief 요소 모드의 저장 — 파일에서 그 요소의 글만 @p elementText 로 바꿔 씁니다. */
        [[nodiscard]] AssetWriteResult saveElement( AssetWriter& writer, const string& elementText ) const;
        /** @brief 현재 값을 타입의 초기값으로 바꿉니다(기록 없음). 읽지 못한 파일의 저장 막기도 푼다. */
        void replaceWithDefault();
        /** @brief 문서를 새로 읽었습니다 — 되돌리기 기록을 비우고 지금이 저장 지점이다. */
        void resetEditState();
        /** @brief 창구(`_pEditRecorder`)의 알림을 받아 구간을 판정합니다. */
        void notifyEdited( string_view label );
        /** @brief 구간이 낸 편집을 되돌리기 한 단계로 올립니다. 끝 값은 처음 되돌릴 때 잡는다(`EditSnapshotHistory::record`). */
        void pushEdit( const DocumentEdit& edit );

    private:
        const TypeInfo*   _pType;
        ReflectedInstance _current; ///< 편집할 현재 값(타입의 기본 생성자로 만든다)
        ReflectedInstance _default; ///< 기본값
        DiskPath          _path;
        string            _elementName; ///< 비면 파일 전체(JSON), 있으면 XML 파일 안의 그 요소

        EditorDocumentState<string>      _state;           ///< 저장한 차이 글 · 저장 지점 · 되돌리기 기록(단계 값은 `captureText` 글)
        unique_ptr<DocumentEditSpan>     _pEditSpan;       ///< 다음 편집의 "전" 글과 끄는 구간. 그리드가 값을 고친 뒤에 알리므로 미리 쥔다
        InteractionDelegate              _readInteraction; ///< 생성자의 @p readInteraction
        unique_ptr<DocumentEditRecorder> _pEditRecorder;   ///< `getEditRecorder`. View 가 include 하지 못하는 헤더라 앞 선언으로 든다
        Delegate<void()>                 _onUndoApplied;   ///< `registerUndoApplied`
        ReadResult                       _readResult;
    };
} // namespace sw::editor
