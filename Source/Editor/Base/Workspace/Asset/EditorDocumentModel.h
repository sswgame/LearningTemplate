/**
 * @file EditorDocumentModel.h
 * @brief 문서를 여는 에디터 뷰모델의 기반입니다. 읽기는 새 값에 하고, 다 읽었을 때만 그 값을 넘겨받습니다.
 * @details 뷰모델마다 load 를 손으로 쓰면 고름 · 경로 · 편집 기록을 읽기 앞에서 비우는 차례가 다시 생긴다(읽기가 지면 열린 문서가 빈 채로 남는다).
 *          그래서 입구(`loadDocument`)는 이 기반 하나가 쥐고, 파생은 두 단계만 구현한다. 읽기(`readDocument`)는 const 라 열린 문서를 바꿀 수 없고,
 *          넘겨받기(`applyDocument`)는 실패가 없는 noexcept 다. 상태는 둘째 단계에서만 바뀐다. 언리얼 재가져오기가 실패하면 옛 에셋을 그대로 두고,
 *          유니티 AssetImporter 가 가져오기와 적용을 나누는 것과 같은 자리다. 값 하나를 읽는 곳은 `StagedRead` 를 쓰고, 이 기반은 뷰모델의 화면 상태까지 묶는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"

#include <utility>

namespace sw::editor
{
    class DocumentEditRecorder;

    /**
     * @class EditorDocumentModel
     * @brief 문서 @p TDocument 를 여는 뷰모델의 기반입니다. 파일 머리말 참고.
     * @tparam TDocument 읽기 단계가 채우는 새 값입니다(기본 생성 · 이동이 되어야 한다).
     */
    template <typename TDocument>
    class EditorDocumentModel
    {
    public:
        /**
         * @brief @p path 의 문서를 새 값에 읽고, `Read` · `Missing`(새 문서)이면 넘겨받습니다.
         * @return `Invalid` 면 열린 문서 · 고름 · 경로가 부르기 전 그대로입니다. 상태 줄만 읽기가 쓴 글로 바뀝니다.
         */
        [[nodiscard]] ReadResult loadDocument( string_view path )
        {
            TDocument                    staged{};
            string                       status;
            expected<ReadResult, string> read = readDocument( path, staged, status );
            if ( read.has_value() == false )
                status = std::move( read.error() );
            const ReadResult result = read.value_or( ReadResult::Invalid );
            if ( status.empty() == false )
                _status = std::move( status );
            if ( result != ReadResult::Invalid )
                applyDocument( path, std::move( staged ), result );
            return result;
        }

        /** @brief 패널이 보이는 상태 줄입니다(읽기 · 저장 · 편집 결과). */
        const string& getStatus() const { return _status; }

        /** @brief 편집 알림 창구를 겁니다. 문서 패널이 만들 때 한 번 건다(`EditorDocumentPanel::getDocumentEditRecorder`). 창구는 패널이 쥐어 이 모델보다 먼저 사라지지 않는다. */
        void setDocumentEditRecorder( const DocumentEditRecorder& recorder ) { _pEditRecorder = &recorder; }

    protected:
        // CRTP 가 아니다 — `TDocument` 는 읽기 단계가 채우는 값 형식이고, 자신을 문서로 쓰는 파생(`BehaviorTreeEditModel`)이 CRTP 꼴로 보일 뿐이다.
        // 생성자는 파생만 부르게 protected 로 둔다(private + friend 는 파생마다 이 기반을 고쳐야 한다).
        // NOLINTNEXTLINE(bugprone-crtp-constructor-accessibility)
        EditorDocumentModel()  = default;
        ~EditorDocumentModel() = default;

        /**
         * @brief 편집 알림 창구입니다. 창구를 걸지 않았으면 멈춘다.
         * @details 편집 연산은 `edit( 이름, 본체 )` 로 고치고, 바뀌었으면 되돌리기 한 단계와 미저장이 된다(위젯이 활성인 동안은 상호작용 구간 하나).
         *          무엇을 고쳤는지와 되돌리기 이름은 모델이 정하고 View 는 연산만 부른다(감사 E-16).
         */
        const DocumentEditRecorder& getEditRecorder() const
        {
            SW_ASSERT( _pEditRecorder != nullptr );
            return *_pEditRecorder;
        }

    private:
        /**
         * @brief @p path 를 @p outStaged 에 읽습니다. 열린 문서는 볼 수만 있습니다.
         * @param outStatus 읽었거나 새 문서일 때 상태 줄에 보일 글입니다. 비워 두면 상태 줄은 그대로입니다.
         * @return `Read`(읽었다) · `Missing`(없는 파일, @p outStaged 를 새 문서로 채운다) · `Invalid`(읽지 못했고 까닭은 읽은 쪽이 이미 남겼다) 중 하나이고, 오류는 읽지 못한 까닭(상태 줄 글)입니다.
         */
        virtual expected<ReadResult, string> readDocument( string_view path, TDocument& outStaged, string& outStatus ) const = 0;
        /** @brief 읽은 값 @p staged 를 열린 문서로 넘겨받고 고름 · 편집 기록을 새 문서에 맞춥니다. @p result 는 `Read` 나 `Missing` 입니다. */
        virtual void applyDocument( string_view path, TDocument&& staged, ReadResult result ) noexcept = 0;

    protected:
        // 상태 줄은 읽기 단계(const)도 실패 문구를 남겨야 해 기반이 든다. 파생은 저장 · 편집 결과를 여기에 바로 쓴다.
        string _status{};

    private:
        const DocumentEditRecorder* _pEditRecorder{ nullptr };
    };
} // namespace sw::editor
