/**
 * @file ZoneVolumeEditModel.h
 * @brief 지역 볼륨 인스펙터 구역의 edit model — 프리셋(프로필 · 변형)에서 물려받은 모듈과 이 자리가 바꾼 모듈을 줄 값으로 모으고, 되돌리기 · 매개변수 덮어쓰기를 요청합니다. ImGui 를 모릅니다.
 * @details View(`ZoneVolumeInspector`)는 컴포넌트 · 프로필 헤더를 보지 않고 이 값만 그린다. 쓰기는 게임 단계 요청 `InspectorComponentEditModel::requestComponentEdit` 하나이고
 *          되돌리기 기록 · 씬 dirty 는 `PropertyGridObjectEdit` 가 남긴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct TypeInfo;
    struct ZoneBehaviorDef;
} // namespace sw

namespace sw::editor
{
    struct EditorPropertyGridTarget;

    /** @brief 모듈 줄 하나의 출처입니다. */
    ENUM()
    enum class ZoneBehaviorOrigin : uint8
    {
        Inherited ENUMERATOR( DisplayName = "inherited" ) = 0, ///< 프리셋 그대로
        Changed   ENUMERATOR( DisplayName = "changed here" ),  ///< 이 자리가 칸 몇 개를 바꿨다
        Replaced  ENUMERATOR( DisplayName = "replaced here" ), ///< 이 자리가 통째로 바꿨다
        Added     ENUMERATOR( DisplayName = "added here" ),    ///< 이 자리가 더했다
        Removed   ENUMERATOR( DisplayName = "removed here" ),  ///< 이 자리가 뺐다
    };

    /** @brief 지역 볼륨 인스펙터 구역의 edit model 입니다. */
    struct ZoneVolumeEditModel
    {
        /** @brief 매개변수 한 줄입니다. 값은 합친 값이다. */
        struct ParamRow
        {
            hashed_string _name{};
            string        _value{};
            bool          _bOwn{ false };        ///< 이 자리가 적은 값
            bool          _bRevertable{ false }; ///< 이 값만 되돌릴 수 있다. 물려받을 값이 있는(프리셋에 있는) 모듈만 — 이 자리가 더한 모듈은 모듈째 되돌린다
        };

        /** @brief 모듈 한 줄입니다. 뺀 모듈은 매개변수가 없다. */
        struct BehaviorRow
        {
            hashed_string      _name{};
            hashed_string      _type{}; ///< 뺀 모듈은 비어 있다
            string             _condition{};
            vector<ParamRow>   _listParam{};
            ZoneBehaviorOrigin _origin{ ZoneBehaviorOrigin::Inherited };
            bool               _bParamEditable{ true }; ///< 통째로 바꾸기 · 빼기 항목은 false — 그 항목은 반사 칸에서 고친다
        };

        /** @brief 구역 하나의 값입니다. */
        struct ViewState
        {
            vector<BehaviorRow> _listBehavior{};           ///< 프리셋 순서대로(합친 결과의 순서), 이 자리가 더한 모듈은 끝에
            bool                _bHasProfile{ false };     ///< 읽을 수 있는 프로필이 걸려 있다
            bool                _bOverridesValid{ false }; ///< 이 자리의 덮어쓰기가 프리셋에 얹힌다
        };

        /** @brief 등록용 형 정보입니다(`EditorInspectorRegistration`). */
        static const TypeInfo* getZoneVolumeComponentType();

        /** @brief 대상 @p target 의 구역 값을 모읍니다. 오브젝트 · 컴포넌트가 없으면 false 입니다. */
        [[nodiscard]] static bool gather( const EditorPropertyGridTarget& target, ViewState& outState );
        /** @brief 프리셋 · 합친 결과 · 이 자리의 덮어쓰기로 모듈 줄을 짓습니다(@p outListRow 를 비우고 채운다). */
        static void populateRows( const vector<ZoneBehaviorDef>& listPreset, const vector<ZoneBehaviorDef>& listMerged, const vector<ZoneBehaviorDef>& listOverride, vector<BehaviorRow>& outListRow );

        /** @brief 모듈 @p behavior 의 덮어쓰기 항목 지우기를 요청합니다. */
        static void requestRevertBehavior( const EditorPropertyGridTarget& target, const hashed_string& behavior );
        /** @brief 매개변수 하나의 덮어쓰기를 지워 물려받은 값으로 되돌리기를 요청합니다. */
        static void requestRevertParam( const EditorPropertyGridTarget& target, const hashed_string& behavior, const hashed_string& param );
        /** @brief 매개변수 하나를 이 자리의 값 @p value 로 덮어쓰기를 요청합니다. */
        static void requestOverrideParam( const EditorPropertyGridTarget& target, const hashed_string& behavior, const hashed_string& param, string_view value );
    };
} // namespace sw::editor
