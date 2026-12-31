/**
 * @file EditorDataLocalization.h
 * @brief 명령 · 패널 · 도구 모드 등록 줄(`SW_EDITOR_COMMAND` · `SW_EDITOR_PANEL` · `SW_EDITOR_TOOL_MODE`)과 에디터 데이터 파일(즐겨찾기 이름)이 든 영어 원문을 지금 언어로 풉니다. 원문이 현지화 키다(수집기 `TextGatherer` 가 등록 줄과 `Meta = "Localizable"` 프로퍼티를 모은다).
 * @details 번역이 없으면 원문 그대로다(번역 없는 언어 · 원문 언어). 언어가 바뀌면 부르는 쪽이 현지화 글 판(`EditorDataLocalization::getRevision`)을 보고 다시 푼다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include <type_traits>

namespace sw
{
    struct EnumInfo;
} // namespace sw

namespace sw::editor
{
    struct SW_EDITOR_API EditorDataLocalization
    {
        /** @brief 열거자 툴팁 키의 꼬리입니다(`Enum.<열거형>.<열거자>.Tooltip`). 수집기(`TextGatherer`)와 `findEnumTooltip` 이 이 하나로 만든다. */
        static constexpr const utf8* kEnumTooltipSuffix = "Tooltip";

        /** @brief @p source 의 지금 언어 글입니다. 빈 글은 빈 글이다. */
        static string localize( string_view source );
        /** @brief 현지화 글 판입니다. 언어 · 표가 바뀌면 오른다(현지화 서비스가 없으면 0). */
        static uint32 getRevision();
        /**
         * @brief 열거형 @p pInfo 의 값 @p value 의 툴팁(`ENUMERATOR( Tooltip = "…" )`)을 지금 언어로 풉니다. 툴팁을 적지 않은 열거자는 표를 보지 않고 빈 글입니다.
         * @details 보일 글은 런타임도 그리므로 `LocalizedText::findEnum` 이다. 툴팁은 에디터만 그린다.
         */
        static const utf8* findEnumTooltip( const EnumInfo* pInfo, int64 value );
    };

    /**
     * @class LocalizedFormatCache
     * @brief 포맷한 글 하나를 입력 @p Key 와 현지화 글 판(`EditorDataLocalization::getRevision`)이 같은 동안 다시 짓지 않고 돌려주는 칸입니다.
     * @details 프레임마다 같은 입력으로 `SW_LOCKEYFORMAT` 을 부르는 에디터 자리(상태줄 · 속성 격자)가 쓴다. `Key` 는 `==` 로 견주는 값 형식이고, 글에 들어가는 입력 전부를 담는다.
     *          에디터만 쓰므로 Engine 이 아니라 여기에 둔다(런타임 UI 가 같은 칸이 필요해지면 그때 올린다).
     */
    template <typename Key>
    class LocalizedFormatCache
    {
    public:
        /** @brief 입력 @p key 와 글 판이 지난번과 같으면 지난 글을, 아니면 @p build() 가 만든 글을 돌려줍니다. 돌려준 참조는 다음 `getOrCreate` 까지 유효합니다. */
        template <typename Build>
        const string& getOrCreate( const Key& key, Build&& build )
        {
            const uint32 revision = EditorDataLocalization::getRevision();
            const bool   bStale   = _bFilled == false || revision != _revision;
            if ( bStale || ( key == _key ) == false )
            {
                _text     = build();
                _key      = key;
                _revision = revision;
                _bFilled  = true;
            }
            return _text;
        }

        /** @brief 입력이 글(`Key` 가 `string`)일 때의 `getOrCreate` 입니다. 글 사본은 바뀔 때만 만든다(검색어처럼 프레임마다 보는 글을 임시 `string` 으로 만들지 않는다). */
        template <typename Build>
        const string& getOrCreateByText( string_view key, Build&& build )
        {
            static_assert( std::is_same_v<Key, string>, "getOrCreateByText needs a string key" );
            const uint32 revision = EditorDataLocalization::getRevision();
            const bool   bStale   = _bFilled == false || revision != _revision;
            if ( bStale || string_view( _key ) != key )
            {
                _text = build();
                _key.assign( key.data(), key.size() );
                _revision = revision;
                _bFilled  = true;
            }
            return _text;
        }

    private:
        string _text{};
        Key    _key{};
        bool   _bFilled{ false };
        uint32 _revision{ 0 };
    };
} // namespace sw::editor
