/**
 * @file EditorPanelRequestSubsystem.h
 * @brief 패널 열기 · 띄우기 요청의 줄입니다. 메뉴 · 명령 · 모델이 넣고 셸이 소비합니다. 에디터 범위가 소유합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/Queue/LockedSwapQueue.h"
#include "Core/Container/vector.h"

#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/Workspace/Layout/EditorPanelOpenRequest.h"

namespace sw::editor
{
    class EditorAssetType;

    /**
     * @class EditorPanelRequestSubsystem
     * @brief 패널 열기 요청을 요청한 순서대로 들고 있다가 셸(`EditorMenuBar::processOpenPanelRequests`)에 넘깁니다.
     * @details 요청은 창 제목이 아니라 패널을 가리킨다. 제목을 키로 받으면 제목이 바뀐 패널의 요청이 말없이 버려진다. 제목은 셸이 찾은 인스턴스에서 읽고, 찾지 못하면 오류로 남긴다.
     */
    class SW_EDITOR_API EditorPanelRequestSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "EditorPanelRequestSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override { _requestQueue.clear(); }

        /** @brief 패널 id 로 열기를 요청합니다. 코드가 아는 패널은 그 클래스의 `kPanelID`(등록 · `findPanel<T>()` 와 같은 상수)를 넘깁니다. */
        void requestOpenPanelByID( string_view panelID );
        /** @brief 열린 패널의 도킹을 풀어 메인 창 밖의 제 OS 창으로 띄우기를 요청합니다(개발 명령 `panel.float` — 보조 창 그리기 · 스왑체인 경로를 시나리오가 본다). */
        void requestFloatPanelByID( string_view panelID );
        /** @brief 애셋 종류 @p type 의 문서를 여는 도구 패널(`EditorPanel::getDocumentType`)을 열기를 요청합니다. */
        void requestOpenDocumentPanel( const EditorAssetType& type );
        /**
         * @brief 에셋 id @p assetPath 를 문서로 받는 패널을 열기를 요청합니다. 여러 패널이 한 종류(Data)를 나눠 받는 문서의 길이다 — 어느 패널인지는 셸이 고른다(`EditorPanelCollectionSubsystem::findPanelForDocument`).
         * @details 받는 패널이 없으면 포커스만 남는다. 문서 자체는 에셋 포커스로 넘기므로 부르는 쪽이 `EditorAssetPathSubsystem::setFocusedAssetPath` 를 먼저 부른다.
         */
        void requestOpenPanelForDocument( string_view assetPath );
        /** @brief 쌓인 열기 요청을 요청한 순서대로 @p outListRequest 에 옮깁니다. 없으면 false 입니다(씬 파일 요청과 같은 꼴 — 한 프레임에 둘이 와도 앞 것이 사라지지 않는다). */
        [[nodiscard]] bool takeOpenPanelRequests( vector<EditorPanelOpenRequest>& outListRequest );

    private:
        LockedSwapQueue<EditorPanelOpenRequest> _requestQueue; ///< 요청한 순서
    };
} // namespace sw::editor
