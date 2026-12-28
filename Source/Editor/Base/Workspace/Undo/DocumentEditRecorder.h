/**
 * @file DocumentEditRecorder.h
 * @brief 문서 패널의 Model 이 편집을 알리는 창구입니다 — 문서 패널(`EditorDocumentPanel`)이 만들어 Model 에 넘기고, 알림은 그 패널의 문서 되돌리기 · dirty 로 간다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"

#include <type_traits>

namespace sw::editor
{
    /**
     * @class DocumentEditRecorder
     * @brief 문서 편집 알림(되돌리기 기록 + dirty)의 창구입니다. Model 이 문서를 바꾼 뒤 `notifyEdited` 로 알린다.
     * @details 알림은 이 창구를 받은 Model 만 한다. View 가 직접 알리면 편집 판정이 View 에 흩어진다(감사 E-16). View 는 이 헤더를 include 할 수 없어(`EditorLayers.toml` `[panelViewGuard]` 의 작업 공간 헤더) 앞 선언만 보고 넘기기만 한다.
     *          언리얼에서 편집 함수가 `Modify()` 를 부르는 쪽이 위젯이 아니라 데이터 쪽인 것, Godot 이 `EditorUndoRedoManager` 를 플러그인(모델)에 넘기는 것과 같은 자리다.
     *          저장 방식은 창구를 만든 쪽이 정한다. 글 문서는 에셋 문서 패널의 문서 글이든 상태 패널의 상태 글이든 `EditorStateTextHistory::getEditRecorder` 하나다.
     *          위젯을 끄는 중인지도 만든 쪽이 읽으므로 Model 은 이름만 넘긴다. 글은 끄는 구간의 시작과 끝에만 만든다(`DocumentEditTransaction`).
     */
    class SW_EDITOR_API DocumentEditRecorder final
    {
    public:
        using RecordDelegate = Delegate<void( string_view label )>;
        using BeginDelegate  = Delegate<void()>;

        /**
         * @param record 바뀐 편집을 알릴 곳입니다.
         * @param begin `edit` 이 mutate 앞에서 부릅니다 — 스냅숏 문서(`EditorDocumentState`)는 여기서 편집 전 값을 잡는다. 글 문서는 묶지 않는다(전 글은 기록 쪽이 든다).
         */
        explicit DocumentEditRecorder( RecordDelegate record, BeginDelegate begin = {} )
            : _record{ std::move( record ) }
            , _begin{ std::move( begin ) }
        {
        }
        DocumentEditRecorder( const DocumentEditRecorder& )            = delete;
        DocumentEditRecorder& operator=( const DocumentEditRecorder& ) = delete;

        /**
         * @brief 문서가 바뀌었음을 알립니다(@p label 은 되돌리기 이름). 위젯이 활성인 동안은 상호작용 구간으로 쥐어 끝에 한 단계로 기록한다.
         * @details 스냅숏 문서의 창구는 받지 않는다 — 바뀐 뒤에는 전 값을 잡을 수 없어 `edit` 만 쓴다.
         */
        void notifyEdited( string_view label ) const
        {
            SW_ASSERT( _begin.isBound() == false );
            _record( label );
        }
        /**
         * @brief 문서를 @p mutate 로 고치고, 바뀐 것이 있으면 @p label 로 알립니다. 반환은 @p mutate 의 답 그대로입니다.
         * @details 모델의 공개 편집 함수가 바꾸기 본체와 알림을 한 꼴로 묶는 입구다. 답은 bool · 개수(0 이면 안 바뀜) · optional · expected 를 받고, 답이 참이면 바뀐 것이다.
         *          답이 없는(`void`) @p mutate 는 늘 바꾼 것으로 알린다 — 바꿀 수 있는지를 부르기 전에 다 본 연산이 쓴다.
         *          언리얼 `FScopedTransaction` 안에서 `Modify()` 뒤에 고치는 자리이고, 바뀐 것이 없으면 단계를 남기지 않는다(Godot 이 `create_action` 을 커밋하지 않는 것).
         */
        template <typename TMutate>
        auto edit( string_view label, TMutate&& mutate ) const -> decltype( mutate() )
        {
            if ( _begin.isBound() )
                _begin();
            if constexpr ( std::is_void_v<decltype( mutate() )> )
            {
                mutate();
                _record( label );
            }
            else
            {
                auto result = mutate();
                if ( static_cast<bool>( result ) )
                    _record( label );
                return result;
            }
        }

    private:
        RecordDelegate _record;
        BeginDelegate  _begin;
    };
} // namespace sw::editor
