/**
 * @file MeshModifierParamTypeInfo.h
 * @brief 모디파이어 매개변수 종류마다의 저장 꼴과, 저장 꼴마다의 다듬기 · 문서 읽기와 쓰기 · GPU 싣기입니다.
 * @details 종류를 더할 때 고치는 곳은 `MeshModifierParamType` 의 그 열거자 한 줄이다(패널 입력칸은 `MeshModifiersPanel` 이 그립니다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class JSONValue;
} // namespace sw

namespace sw::editor
{
    enum class MeshModifierParamType : uint8;
    struct MeshModifierParamDef;
    struct MeshModifierParamRange;
    struct MeshModifierParamValue;

    /** @brief `MeshModifierParamValue` 의 어느 칸을 쓰는지입니다. */
    ENUM()
    enum class MeshModifierStorageType : uint8
    {
        Scalar = 0, ///< `_value._x`
        Vector3,    ///< `_value`
        Curve,      ///< `_curve`
        CurveList,  ///< `_listCurve`
        NumberList, ///< `_listNumber`
        Text,       ///< `_text`
        TextList,   ///< `_listText`
        Count
    };

    /** @brief 매개변수 종류 하나의 성질입니다. 값은 열거자 옆에 적는다(`MeshModifierParamType` 의 `ENUMERATOR( Data )`). */
    struct MeshModifierParamTypeInfo
    {
        MeshModifierStorageType _storageType;
        /** @brief 유한한 수를 종류의 규칙(범위 · 반올림)으로 다듬습니다. 수 하나를 담는 종류만 있고 나머지는 nullptr 입니다. */
        float32 ( *_conformScalar )( const MeshModifierParamRange& range, float32 value );

        static const MeshModifierParamTypeInfo& find( MeshModifierParamType type );

        static float32 conformFloat( const MeshModifierParamRange& range, float32 value );
        static float32 conformInt( const MeshModifierParamRange& range, float32 value );
        static float32 conformBool( const MeshModifierParamRange& range, float32 value );
        static float32 conformAxis( const MeshModifierParamRange& range, float32 value );
    };

    /** @brief 저장 꼴 하나의 줄입니다. */
    struct MeshModifierStorageInfo
    {
        bool _bPackedAfterFixed; ///< GPU 에는 길이가 고정인 매개변수 뒤에 싣는다
        /** @brief @p source 의 제 칸을 선언 규칙(범위 · 정렬 · 항목 수 상한)으로 다듬어 @p inoutTarget 에 넣습니다. */
        void ( *_conform )( const MeshModifierParamDef& def, const MeshModifierParamValue& source, MeshModifierParamValue& inoutTarget );
        void ( *_writeJSON )( const MeshModifierParamValue& value, const JSONValue& target );
        /** @brief 문서 값의 모양이 저장 꼴과 다르면 false 입니다. */
        bool ( *_readJSON )( const JSONValue& source, MeshModifierParamValue& outValue );
        /** @brief `MeshModifier::packGPUParams` 의 배치로 싣습니다. 싣지 않는 꼴은 nullptr 입니다. */
        void ( *_packGPU )( const MeshModifierParamDef& def, const MeshModifierParamValue& value, vector<float4>& outListValue );

        /** @brief @p type 의 저장 꼴의 줄입니다. */
        static const MeshModifierStorageInfo& find( MeshModifierParamType type );
    };
} // namespace sw::editor
