/**
 * @file AnimationGraphNameDraft.h
 * @brief 애니메이션 그래프 패널의 이름 칸(파라미터 이름 · 포즈 노드 입력 · 섹션 이름)이 함께 쓰는 초안입니다(ImGui 없음).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include <utility>

namespace sw::editor
{
    /**
     * @class AnimationGraphNameDraft
     * @brief 한 번에 하나만 치는 이름 칸들의 초안입니다(칸마다 버퍼를 두지 않는다). 그리는 칸 차례로 `prepare` → 위젯 → `onActivated` · `onDeactivated` 를 부른다.
     * @details 위에 그린 칸 B 를 누르면 같은 프레임에 B 의 활성이 앞 칸 A 의 비활성보다 먼저 온다. 그때 A 의 초안을 떠나는 칸 자리로 옮겨 두어야 A 의 비활성이 친 글을 받는다.
     *          옮기지 않으면 A 는 값 사본을 보고 확정하지 않아 친 이름이 알림 없이 사라진다.
     */
    class AnimationGraphNameDraft
    {
    public:
        /** @brief 칸 @p fieldID 가 그릴 글입니다. 치는 칸 · 떠나는 칸이면 그 초안, 아니면 @p value 의 사본입니다. 다음 `prepare` 까지 유효합니다. */
        string& prepare( uint32 fieldID, string_view value )
        {
            if ( fieldID == _activeID )
                return _activeText;
            if ( fieldID == _leavingID )
                return _leavingText;
            _shownText = string( value );
            return _shownText;
        }
        /** @brief 칸 @p fieldID 가 활성이 됐습니다(@p text 는 방금 그린 글). 다른 칸을 치던 중이면 그 초안을 떠나는 칸 자리로 옮긴다. */
        void onActivated( uint32 fieldID, const string& text )
        {
            if ( fieldID == _activeID )
                return;
            string fresh = text; // @p text 가 이 초안의 칸일 수 있다
            if ( _activeID != 0 )
            {
                _leavingID   = _activeID;
                _leavingText = std::move( _activeText );
            }
            _activeID   = fieldID;
            _activeText = std::move( fresh );
        }
        /** @brief 칸 @p fieldID 가 비활성이 됐습니다. 그 칸의 초안 자리를 비운다(글은 부른 쪽이 먼저 읽는다). */
        void onDeactivated( uint32 fieldID )
        {
            if ( fieldID == _activeID )
                _activeID = 0;
            else if ( fieldID == _leavingID )
                _leavingID = 0;
        }

    private:
        string _activeText;     ///< 치는 칸의 글
        string _leavingText;    ///< 다른 칸이 활성이 되어 비활성을 기다리는 칸의 글
        string _shownText;      ///< 치지 않는 칸이 보이는 글(그릴 때마다 값에서 다시 쓴다)
        uint32 _activeID{ 0 };  ///< 치는 칸의 ImGui id(0 = 없음)
        uint32 _leavingID{ 0 }; ///< 떠나는 칸의 ImGui id(0 = 없음)
    };
} // namespace sw::editor
