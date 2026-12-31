/**
 * @file EditorDocumentReadJob.h
 * @brief 문서 하나를 워커에서 미리 읽어 두고 문서 모델이 넘겨받는 잡입니다. 읽기가 큰 문서(오디오 이벤트 라이브러리 · 텍스처)가 창의 첫 프레임을 막지 않게 합니다.
 * @details 창은 그리기마다 `prepare` 로 묻고, 다 읽었으면 모델의 `readDocument` 가 `take` 로 가져간다. 읽어 둔 것은 한 번만 넘기고, `take` 가 없던 직접 읽기는 도는 잡의 결과도 버린다 —
 *          남기면 나중에 같은 문서를 열 때 디스크의 지금 내용이 아니라 옛 내용이 열린다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Editor/Base/Job/EditorBackgroundJob.h"

namespace sw::editor
{
    /**
     * @class EditorDocumentReadJob
     * @brief 파일 머리말 참고.
     * @tparam TRequest 워커에 넘기는 읽을 문서입니다. 에셋 id `string _path` 를 가지고, 디스크 자리처럼 에디터 범위에서 풀 것은 게임 스레드가 채운다.
     * @tparam TRead 워커가 읽은 것입니다. 요청의 `string _path` 를 그대로 가진다.
     */
    template <typename TRequest, typename TRead>
    class EditorDocumentReadJob
    {
    public:
        EditorDocumentReadJob()
            : _job{}
            , _read{}
            , _readingPath{}
        {
        }

        /**
         * @brief @p request 의 문서를 다 읽었으면 그것을, 아니면 nullptr 를 돌려줍니다. 읽는 중이 아니면 본문 @p Read 를 워커에 냅니다.
         * @details 같은 문서를 읽는 중이면 기다리고, 그새 다른 문서를 골랐으면 새로 낸다(앞 요청의 결과는 잡이 버린다).
         */
        template <typename EditorBackgroundJob<TRequest, TRead>::JobFunction Read>
        const TRead* prepare( string_view name, TRequest request )
        {
            if ( isReadyFor( request._path ) )
                return &*_read;
            TRead                read{};
            const AsyncLoadState state = _job.take( read );
            if ( state == AsyncLoadState::Ready && read._path == request._path )
            {
                _read = std::move( read );
                return &*_read;
            }
            if ( state != AsyncLoadState::Pending || _readingPath != request._path )
            {
                _readingPath = request._path;
                _job.template start<Read>( name, std::move( request ) );
            }
            return nullptr;
        }

        /** @brief 읽어 둔 것이 문서 @p path 면 넘겨줍니다. 아니면 도는 잡까지 버리고 빈 값입니다 — 부른 쪽이 디스크에서 바로 읽는다. */
        optional<TRead> take( string_view path )
        {
            optional<TRead> taken;
            if ( isReadyFor( path ) )
                taken = std::move( _read );
            discard();
            return taken;
        }

        /** @brief 읽어 둔 것과 도는 잡의 결과를 버립니다. */
        void discard()
        {
            _job.discard();
            _read.reset();
            _readingPath.clear();
        }

    private:
        bool isReadyFor( string_view path ) const { return _read.has_value() && string_view{ _read->_path } == path; }

    private:
        EditorBackgroundJob<TRequest, TRead> _job;
        optional<TRead>                      _read;        ///< 워커가 읽어 온, 아직 넘겨받지 않은 문서
        string                               _readingPath; ///< `_job` 에 마지막으로 낸 문서
    };
} // namespace sw::editor
