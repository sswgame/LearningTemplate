/**
 * @file CatalogCurve.h
 * @brief 카탈로그 문서 안에서 곡선(`FloatCurve`: `<_listKey>` 아래 `<FloatCurveKey _time _value _interpolation/>`)과 색 그래디언트(`REFLECT( Meta = "ColorGradient" )` 형식의 네 곡선)를 찾고, 키를 더하는 ImGui 없는 도우미입니다.
 * @details 카탈로그 편집기의 표는 루트 바로 아래 원소의 속성만 칸으로 보여 주므로 VFX 효과 파일(`*.vfx.xml`)처럼 곡선이 깊이 중첩된 파일의 곡선은 표로 못 고쳤다.
 *          이 도우미는 한 원소 아래의 모든 곡선을 모아 "곡선 편집" 창(`CatalogTableEditor`)에 넘긴다. 키 값을 고치는 일은 기존 셀 편집(`CatalogDocument::setCell`)과 같은 길이고 원문의 주석 · 들여쓰기가 남는다.
 *          곡선인지는 이름이 아니라 모양으로 판정한다(`_listKey` 자식이 있는 원소) - VFX 의 `_sizeOverLife` 도, 앞으로 곡선을 쓰는 다른 데이터 종류도 같은 길을 쓴다.
 *          그래디언트 채널은 원소 → 형식 연결로 안다: 루트 원소 이름의 반사 형식에서 칸을 따라 내려가 `ColorGradient` 메타를 단 형식의 칸이면 그 선언 차례가 채널이다.
 *          키가 없는 채널(`<_green/>`)도 이 선언으로 곡선이 된다. 반사 형식이 없는 파일은 그래디언트가 없다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Curve/FloatCurve.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct FloatCurve;
} // namespace sw

namespace sw::editor
{
    class CatalogDocument;
    class CatalogXMLText;

    /** @brief 곡선 키 하나입니다. 값을 못 읽은 키는 `_bValid` 가 false 입니다(글 상자로 고치게 둔다). */
    struct CatalogCurveKey
    {
        int32   _elementIndex{}; ///< 키 원소 번호(읽을 때 채운다)
        float32 _time{ 0.0f };
        float32 _value{ 0.0f };
        string  _interpolation{};
        bool    _bValid{ false };
    };

    struct CatalogGradient;

    /** @brief 곡선 하나입니다. */
    REFLECT( DevReflect )
    struct CatalogCurve
    {
        REFLECT_BODY( DevReflect );
        string                  _label{};           ///< 소유 원소 아래 경로(`VFXEmitterDef(Smoke)/_colorOverLife/_red`)
        string                  _channel{};         ///< 곡선 원소의 이름(`_red`). 표시 · 찾기에만 쓰고 뜻은 `_gradientChannel` 이 정한다
        int32                   _elementIndex{};    ///< 곡선 원소 번호(읽을 때 채운다)
        int32                   _parentIndex{};     ///< 곡선을 담은 원소 번호(읽을 때 채운다)
        optional<uint32>        _gradientChannel{}; ///< `ColorGradient` 형식의 칸이면 그 선언 차례(0 R · 1 G · 2 B · 3 A). 아니면 비어 있다
        vector<CatalogCurveKey> _listKey{};

        // 곡선 찾기 · 표본 · 키 더하기.
        /** @brief 곡선 키 원소의 이름입니다. */
        static constexpr const utf8* kKeyElementName = "FloatCurveKey";
        /** @brief 키 목록 원소의 이름입니다(곡선 원소의 자식, `FloatCurve` 의 칸). */
        static constexpr const utf8* kKeyListName = SW_PROPERTY_NAME_TEXT( FloatCurve, _listKey );
        // 키 원소의 속성 이름입니다(`FloatCurveKey` 의 칸). 곡선 창의 값 칸도 이 이름으로 고친다.
        static constexpr const utf8* kKeyTimeName          = SW_PROPERTY_NAME_TEXT( FloatCurveKey, _time );
        static constexpr const utf8* kKeyValueName         = SW_PROPERTY_NAME_TEXT( FloatCurveKey, _value );
        static constexpr const utf8* kKeyInterpolationName = SW_PROPERTY_NAME_TEXT( FloatCurveKey, _interpolation );

        /** @brief @p ownerElement 아래(자기 포함 안 함)의 곡선을 문서 순서로 모읍니다. 먼저 출력 목록을 비웁니다. */
        static void collectCurves( const CatalogXMLText& parsed, int32 ownerElement, vector<CatalogCurve>& outListCurve );
        /**
         * @brief 곡선 목록에서 경로 @p label 의 곡선입니다. 없으면 nullptr 입니다.
         * @details 창이 고른 곡선은 원소 번호가 아니라 이 경로로 다시 찾는다. 번호는 문서 순서라 앞 곡선에 키를 더하거나 빼면 밀려 다른 원소를 가리킨다.
         */
        [[nodiscard]] static const CatalogCurve* findByLabel( const vector<CatalogCurve>& listCurve, string_view label );
        /** @brief 곡선 목록에서 네 채널이 다 있는 묶음을 모읍니다. 먼저 출력 목록을 비웁니다. */
        static void collectGradients( const vector<CatalogCurve>& listCurve, vector<CatalogGradient>& outListGradient );
        /** @brief 읽은 키로 엔진 곡선을 짓습니다. 읽지 못한 키는 건너뜁니다. 정렬과 자동 접선을 마친 곡선입니다. */
        static FloatCurve makeFloatCurve( const CatalogCurve& curve );
        /**
         * @brief 그래디언트의 색을 @p sampleCount 개 표본으로 냅니다(시각 0 ~ 네 채널의 가장 늦은 키, 각 채널은 0 ~ 1 로 자른다).
         * @return 키가 없는 채널이 있으면 false 입니다(띠 대신 빈 틀을 그린다).
         */
        [[nodiscard]] static bool trySampleGradient( const vector<CatalogCurve>& listCurve, const CatalogGradient& gradient, uint32 sampleCount, vector<float4>& outListColor );
        /**
         * @brief 곡선의 끝에 키를 더합니다. `_listKey` 가 없으면(`<_red/>`) 먼저 만듭니다. 새 키는 마지막 키 뒤 0.1 에 같은 값(키가 없으면 시각 0 값 1)이고 보간은 `Linear` 입니다.
         * @details 사본에서 고쳐 한 번에 넣는다 — 되돌리기 한 번에 키와 목록이 함께 사라지고, 실패하면 문서는 그대로다.
         * @return 더했으면 true 입니다. 아니면 문서의 `getError` 에 이유가 있습니다.
         */
        [[nodiscard]] static bool addKey( CatalogDocument& inoutDocument, int32 curveElementIndex );
        /**
         * @brief 그래프에서 고친 곡선 @p edited 를 문서의 곡선 원소 @p curveElementIndex 에 적습니다(키를 끌기 · 메뉴로 더하기 · 지우기 — 언리얼 Curve Editor 처럼 그래프에서 바로 고친다).
         * @details 읽은 키(값을 못 읽은 키는 그대로 둔다)를 시각 순으로 @p edited 의 키와 짝지어 `_time` · `_value` · `_interpolation` 을 고치고, 남는 키는 지우고 모자란 키는 더한다.
         *          사본에서 고쳐 한 번에 넣으므로 끌기 하나가 되돌리기 한 단계다. 접선은 적지 않는다(카탈로그 곡선은 자동 접선만 읽는다, `makeFloatCurve`).
         * @return 문서가 바뀌었으면 true 입니다. 같은 자리에 놓았으면 false(오류 없음), 실패하면 문서는 그대로이고 `getError` 에 이유가 있습니다.
         */
        [[nodiscard]] static bool applyEditedCurve( CatalogDocument& inoutDocument, int32 curveElementIndex, const FloatCurve& edited );

    private:
        /** @brief 곡선의 값을 @p sampleCount 개 표본으로 냅니다(시각 0 ~ @p endTime). 키가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool trySample( const CatalogCurve& curve, float32 endTime, uint32 sampleCount, vector<float32>& outListValue );
        /** @brief 곡선의 마지막 키 시각입니다(1 보다 작으면 1). 표본 구간을 정한다. */
        FUNCTION( TestCallable )
        static float32 computeEndTime( const CatalogCurve& curve );
    };

    /** @brief 같은 부모 아래 네 채널이 다 있는 곡선 묶음입니다(`_curves` 의 인덱스). */
    struct CatalogGradient
    {
        /** @brief 그래디언트 형식에 다는 반사 메타입니다. 칸 넷(선언 차례 R · G · B · A)이 모두 곡선이어야 한다. */
        static constexpr const utf8* kMeta = "ColorGradient";
        /** @brief 채널 수입니다. */
        static constexpr uint32 kChannelCount = 4;

        string _label{};
        int32  _red{ 0 }; ///< 네 칸은 묶음이 다 있을 때만 만들어 늘 채워진다(`collectGradients`)
        int32  _green{ 0 };
        int32  _blue{ 0 };
        int32  _alpha{ 0 };
    };
} // namespace sw::editor
