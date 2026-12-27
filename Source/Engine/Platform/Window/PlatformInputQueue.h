/**
 * @file PlatformInputQueue.h
 * @brief 콜백으로 입력을 받는 창(웹 · Android · Wayland)이 입력과 글을 받은 차례대로 모았다가 한 번에 비우는 큐입니다.
 * @details 받은 자리에서 바로 엔진에 넘기면 프레임 중간(렌더 · 갱신 도중)에 입력이 끼어든다 — 그래서 모았다가 메시지 처리 시점(`processMessages`)에 넘긴다(SDL 의 이벤트 큐와 같은 모양, 기억).
 *          글은 길이 제한 없이 담는다(입력기는 문장을 확정한다) — `PlatformInputEvent` 의 고정 칸에 실으면 잘린다(감사 P-4). 입력 큐를 넓히지 않고 글마다 온 자리(그때까지 모인 입력 수)만 기억해
 *          백스페이스와 글자가 한 프레임에 섞여도 순서가 맞다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Platform/Window/PlatformInputEvent.h"
#include "Engine/Platform/Window/WindowTextInputEvent.h"

namespace sw
{
    /** @class PlatformInputQueue @brief 입력 · 글 큐입니다. 창 스레드 하나가 쌓고 비운다(잠금 없음). */
    class PlatformInputQueue
    {
    public:
        void pushInput( const PlatformInputEvent& event ) { _listInput.push_back( event ); }

        void pushText( WindowTextInputType type, string_view text )
        {
            PendingText pending;
            pending._inputPosition = _listInput.size();
            pending._type          = type;
            pending._text.assign( text.data(), text.size() );
            _listText.push_back( std::move( pending ) );
        }

        /**
         * @brief 모은 것을 받은 차례대로 @p onInput(`void( const PlatformInputEvent& )`) · @p onText(`void( WindowTextInputType, const string& )`)에 넘기고 비웁니다.
         * @details 넘기는 동안 처리기가 창을 다시 불러 새로 모을 수 있어 사본을 돈다. 다 돈 버퍼는 큐에 돌려줘 프레임마다 새로 할당하지 않는다(그 사이 새로 모았으면 그 큐를 둔다).
         */
        template <typename OnInput, typename OnText>
        void flush( OnInput&& onInput, OnText&& onText )
        {
            vector<PlatformInputEvent> listInput = std::move( _listInput );
            vector<PendingText>        listText  = std::move( _listText );
            _listInput.clear();
            _listText.clear();
            size_t textIndex = 0;
            for ( size_t inputIndex = 0; inputIndex <= listInput.size(); ++inputIndex )
            {
                // 이 입력 앞에 온 글을 먼저 넘긴다.
                for ( ; textIndex < listText.size() && listText[textIndex]._inputPosition <= inputIndex; ++textIndex )
                {
                    onText( listText[textIndex]._type, listText[textIndex]._text );
                }
                if ( inputIndex < listInput.size() )
                    onInput( listInput[inputIndex] );
            }
            listInput.clear();
            listText.clear();
            if ( _listInput.empty() )
                _listInput = std::move( listInput );
            if ( _listText.empty() )
                _listText = std::move( listText );
        }

    private:
        /** @brief 모은 글 하나와 그 글이 온 자리(그때까지 모인 입력 수)입니다. */
        struct PendingText
        {
            size_t              _inputPosition{ 0 };
            WindowTextInputType _type{ WindowTextInputType::Commit };
            string              _text;
        };

        vector<PlatformInputEvent> _listInput;
        vector<PendingText>        _listText;
    };
} // namespace sw
