/**
 * @file UserSettingsViewModel.h
 * @brief 사용자 설정 창의 ViewModel 과 ViewState 입니다. 호스트의 사용자 설정 매니저(`UserSettingsSubsystem`)를 읽어 값으로 모으고, 보류 · 적용 · 되돌리기를 명령으로 받습니다. ImGui 를 모릅니다.
 * @details 패널(`UserSettingsPanel`)은 매니저 헤더를 보지 않는다(`docs/agents/EditorUI.md` MVVM 계약). 값은 게임 메뉴가 쓰는 바인딩 API 그대로 읽고 쓰며,
 *          플레이어 옵션은 문서가 아니라 되돌리기에 남지 않는다(적용 · 되돌리기 단추가 그 일을 한다. 언리얼 Game User Settings 와 같다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSchema.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class UserSettingsSubsystem;
} // namespace sw

namespace sw::editor
{
    /** @brief 열거형 설정의 선택지 한 줄입니다. */
    struct UserSettingsChoiceRow
    {
        string _value{}; ///< 저장 · 비교하는 값
        string _label{}; ///< 보일 이름(스키마 `text` 현지화, 없으면 값)
    };

    /** @brief 설정 한 줄의 값입니다. 종류(`_type`)에 맞는 칸만 뜻이 있다. */
    struct UserSettingsRow
    {
        hashed_string   _id{};
        string          _label{};       ///< 보일 이름(스키마 `text` 현지화, 없으면 id)
        string          _description{}; ///< 툴팁에 보일 설명(스키마 `description` 현지화, 없으면 빈 글)
        string          _value{};       ///< 메뉴가 보일 값 글(보류 값이 있으면 그것)
        string          _valueLabel{};  ///< 열거형: 지금 값의 선택지 이름(빈 값이면 `(default)`)
        string          _glyph{};       ///< 키 바인딩: 키 표기
        float64         _minValue{ 0.0 };
        float64         _maxValue{ 0.0 };
        float32         _floatValue{ 0.0f };
        int32           _intValue{ 0 };
        UserSettingType _type{ UserSettingType::Bool };
        bool            _bTypedValue{ false }; ///< bool · int · float 읽기 핸들이 풀렸다(못 풀면 매니저가 오류를 남기고 칸을 그리지 않는다)
        bool            _bBoolValue{ false };
        bool            _bPending{ false };
        bool            _bEnabled{ false };
    };

    /** @brief 사용자 설정 창이 한 프레임 그릴 값입니다. 포인터 · 참조를 두지 않는다(MVVM 계약). */
    struct UserSettingsViewState
    {
        /** @brief 범주(탭) 하나입니다. 설정 줄은 열린 탭만 `UserSettingsViewModel::collectRows` 로 모은다. */
        struct CategoryRow
        {
            hashed_string _id{};
            string        _label{}; ///< 탭에 보일 이름(`UserSettingsViewModel::getCategoryLabel`)
        };

        vector<CategoryRow> _listCategory{}; ///< 비면 스키마를 읽지 않은 것이다
        string              _status{};       ///< 마지막 명령이 실패했을 때의 한 줄
        float32             _confirmSecondsLeft{ 0.0f };
        bool                _bPending{ false };
        bool                _bRestartRequired{ false };
        bool                _bAwaitingConfirm{ false };
    };

    /** @brief 사용자 설정 창의 ViewModel 입니다. 파일 머리말 참고. */
    REFLECT( DevReflect )
    class UserSettingsViewModel
    {
    public:
        REFLECT_BODY( DevReflect );
        UserSettingsViewModel();

        /** @brief 범주 목록과 보류 · 확인 상태를 @p outState 에 채웁니다. */
        void gather( UserSettingsViewState& outState );
        /** @brief 범주 @p categoryID 의 설정 줄을 모읍니다. 열린 탭은 그리는 도중에야 알 수 있어, 창은 탭이 열린 자리에서 그 범주만 부른다. */
        void collectRows( const hashed_string& categoryID, vector<UserSettingsRow>& outListRow );
        /** @brief 열거형 설정 @p id 의 선택지를 모읍니다. 콤보가 열리는 프레임에만 부른다(닫힌 줄은 선택지를 짓지 않는다). */
        void collectChoices( const hashed_string& id, vector<UserSettingsChoiceRow>& outListChoice );

        void setPendingBool( const hashed_string& id, bool bValue );
        void setPendingInt( const hashed_string& id, int32 value );
        void setPendingFloat( const hashed_string& id, float32 value );
        /** @brief 열거형 · 글 설정의 보류 값을 넣습니다. */
        void setPendingText( const hashed_string& id, string_view value );
        /** @brief 키 슬롯 글을 보류합니다. 겹치면 맞바꾼다(키를 눌러 받는 창은 게임 메뉴의 일이다). */
        void setPendingBinding( const hashed_string& id, string_view slotText );
        void applyPending();
        void revertPending();
        /** @brief 범주 @p categoryID 의 설정을 기본값으로 보류합니다. */
        void resetCategory( const hashed_string& categoryID );
        /** @brief 확인 대기 중인 화면 방식 · 해상도를 받아들입니다(게임 메뉴의 "이 화면을 유지할까요?" 의 유지). */
        void confirmDisplayChange();
        /** @brief 확인 대기 중인 화면 방식 · 해상도를 지금 되돌립니다(남은 시간을 한 번에 흘린다). */
        void revertDisplayChangeNow();

    private:
        /** @brief 사용자 설정 매니저입니다. 에디터가 서 있을 때(그리기 · 명령)만 부른다. 없으면 멈춘다. */
        static UserSettingsSubsystem& getUserSettings();
        /** @brief 보류 결과가 실패면 상태 줄에 적고, 받았으면 상태 줄을 비웁니다. */
        void reportSetResult( const hashed_string& id, UserSettingSetResult result );
        /** @brief 범주 탭에 보일 이름입니다(스키마 `text` 현지화 키, 없으면 id). 자체 테스트가 탭을 이 이름으로 찾는다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static const utf8* getCategoryLabel( const UserSettingCategoryDef& category );

    private:
        string                        _status;     ///< 마지막 명령의 실패 한 줄(성공하면 빈다)
        vector<const UserSettingDef*> _listDef;    ///< `collectRows` 가 부를 때마다 다시 쓰는 저장 공간
        vector<UserSettingOption>     _listChoice; ///< `collectRows` · `collectChoices` 가 열거형마다 다시 쓰는 저장 공간
    };
} // namespace sw::editor
