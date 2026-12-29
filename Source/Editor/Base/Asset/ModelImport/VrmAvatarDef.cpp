/**
 * @file VrmAvatarDef.cpp
 * @brief VRM 아바타 정보(humanoid · 표정 · 스프링 본 · 1인칭) 읽기와 런타임 형식(얼굴 리그 · 후처리 리그) 쓰기입니다.
 * @details 0.x 와 1.0 의 대응:
 *          - humanoid: 0.x `humanBones[] { bone, node }` · 1.0 `humanBones { <이름>: { node } }`. 0.x 엄지 `ThumbProximal` · `ThumbIntermediate` 는 1.0 의
 *            `ThumbMetacarpal` · `ThumbProximal` 이다. 유니티 Mecanim 근육 값(armStretch, min/max 등)은 엔진에 대응이 없어 옮기지 않는다.
 *          - 표정: 0.x `blendShapeGroups[] { presetName, binds[] { mesh, index, weight 0..100 } }` · 1.0 `expressions { preset, custom }`
 *            `{ morphTargetBinds[] { node, index, weight 0..1 } }`. 머티리얼 색 · 텍스처 표정은 옮기지 않는다(무시 목록).
 *          - 스프링 본: 0.x `secondaryAnimation.boneGroups`(루트 본 + 그룹 값) · 1.0 `VRMC_springBone.springs`(관절마다 값). 0.x 의 키 `stiffiness` 는 원본 철자다.
 *          - 1인칭: 0.x `firstPerson { firstPersonBone, firstPersonBoneOffset, meshAnnotations[] { mesh, firstPersonFlag } }` ·
 *            1.0 `firstPerson.meshAnnotations[] { node, type }` 와 `lookAt.offsetFromHeadBone`(본은 humanoid head). 시선(lookAt)의 나머지는 옮기지 않는다.
 */
#include "pch.h"

#include "Editor/Base/Asset/ModelImport/VrmAvatarDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Asset/ModelImport/ModelImportJSON.h"

#include "Engine/Animation/Facial/FacialRig.h"
#include "Engine/Animation/Rig/RigNodeParams.h"
#include "Engine/Animation/Rig/RigSpringChain.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    // VRM 확장 객체의 값 키를 읽는 리플렉션 구조체입니다(`ModelImportJSON::overlayExternal`). 키 이름이 칸 이름이고(`_bIsBinary` → `isBinary`), 노드 · 메시 번호와
    // 하위 객체 배열, 옮기지 않는 키는 읽는 쪽이 손으로 읽는다. 적지 않은 칸은 부르는 쪽이 넣어 둔 값(명세 · UniVRM 의 기본값)이라 칸 초기값은 형식일 뿐이다.
    /** @brief 값 키가 없는 객체입니다(키가 모두 하위 객체 · 번호 · 옮기지 않는 키). 모르는 키를 무시 목록에 모으려고 읽는다. */
    REFLECT()
    struct VrmKeysOnlyParams
    {
        REFLECT_BODY();
    };

    /** @brief 이름 하나만 값인 객체입니다(1.0 콜라이더 그룹 · 스프링). */
    REFLECT()
    struct VrmNamedParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
    };

    /** @brief 0.x `humanoid.humanBones` 원소입니다. */
    REFLECT()
    struct Vrm0HumanBoneParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _bone{};
    };

    /** @brief 0.x `blendShapeMaster.blendShapeGroups` 원소입니다. */
    REFLECT()
    struct Vrm0BlendShapeGroupParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY()
        string _presetName{};
        PROPERTY()
        bool _bIsBinary{ false };
    };

    /** @brief 표정 바인드의 가중치입니다(0.x 는 0..100, 1.0 은 0..1). */
    REFLECT()
    struct VrmBindParams
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _weight{ 0.0f };
    };

    /** @brief 구 콜라이더입니다(0.x `colliders` 원소, 1.0 `shape.sphere`). 위치는 원본 공간이다. */
    REFLECT()
    struct VrmSphereParams
    {
        REFLECT_BODY();

        PROPERTY()
        float3 _offset{};
        PROPERTY()
        float32 _radius{ 0.0f };
    };

    /** @brief 1.0 `shape.capsule` 입니다. 위치는 원본 공간이다. */
    REFLECT()
    struct VrmCapsuleParams
    {
        REFLECT_BODY();

        PROPERTY()
        float3 _offset{};
        PROPERTY()
        float3 _tail{};
        PROPERTY()
        float32 _radius{ 0.0f };
    };

    /** @brief 0.x `secondaryAnimation.boneGroups` 원소의 값입니다. `stiffiness` 는 원본 철자다. 중력 방향은 원본 공간이다. */
    REFLECT()
    struct Vrm0BoneGroupParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _comment{};
        PROPERTY( Name = "stiffiness" )
        float32 _stiffness{ 0.0f };
        PROPERTY()
        float32 _gravityPower{ 0.0f };
        PROPERTY( Name = "gravityDir" )
        float3 _gravityDirection{};
        PROPERTY()
        float32 _dragForce{ 0.0f };
        PROPERTY()
        float32 _hitRadius{ 0.0f };
    };

    /** @brief 1.0 `springs.joints` 원소의 값입니다. 중력 방향은 원본 공간이다. */
    REFLECT()
    struct Vrm1JointParams
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _hitRadius{ 0.0f };
        PROPERTY()
        float32 _stiffness{ 0.0f };
        PROPERTY()
        float32 _gravityPower{ 0.0f };
        PROPERTY( Name = "gravityDir" )
        float3 _gravityDirection{};
        PROPERTY()
        float32 _dragForce{ 0.0f };
    };

    /** @brief 0.x `firstPerson` 의 눈 위치입니다(원본 공간). */
    REFLECT()
    struct Vrm0FirstPersonParams
    {
        REFLECT_BODY();

        PROPERTY()
        float3 _firstPersonBoneOffset{};
    };

    /** @brief 0.x `firstPerson.meshAnnotations` 원소입니다. */
    REFLECT()
    struct Vrm0MeshAnnotationParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _firstPersonFlag{};
    };

    /** @brief 1.0 `firstPerson.meshAnnotations` 원소입니다. */
    REFLECT()
    struct Vrm1MeshAnnotationParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _type{};
    };

    /** @brief 1.0 표정 하나의 값 키입니다. override 셋은 `none` · `block` · `blend` 글이라 손으로 읽는다. */
    REFLECT()
    struct Vrm1ExpressionParams
    {
        REFLECT_BODY();

        PROPERTY()
        bool _bIsBinary{ false };
    };

    /** @brief 1.0 `lookAt` 의 눈 위치입니다(원본 공간). */
    REFLECT()
    struct Vrm1LookAtParams
    {
        REFLECT_BODY();

        PROPERTY()
        float3 _offsetFromHeadBone{};
    };

    namespace
    {
        struct VrmAvatarDefInternal
        {
            /** @brief 0.x 바인드에 가중치를 적지 않았을 때입니다(UniVRM, 0..100 단위). 1.0 은 `VrmAvatarDef::Expression::Bind::_weight` 의 초기값(1)이다. */
            static constexpr float32 kVrm0FullWeight = 100.0f;
            /** @brief 0.x 본 그룹에 적지 않았을 때의 끌림 · 충돌 반지름입니다(UniVRM). 나머지와 1.0 은 `VrmAvatarDef::Spring::Joint` 의 초기값이다. */
            static constexpr float32 kVrm0DragForce = 0.4f;
            static constexpr float32 kVrm0HitRadius = 0.02f;

            /** @brief VRM 1.0 humanoid 본 이름 전부(55)입니다. */
            static constexpr string_view kArrHumanBone[] = {
                "hips", "spine", "chest", "upperChest", "neck", "head", "leftEye", "rightEye", "jaw",
                "leftUpperLeg", "leftLowerLeg", "leftFoot", "leftToes", "rightUpperLeg", "rightLowerLeg", "rightFoot", "rightToes",
                "leftShoulder", "leftUpperArm", "leftLowerArm", "leftHand", "rightShoulder", "rightUpperArm", "rightLowerArm", "rightHand",
                "leftThumbMetacarpal", "leftThumbProximal", "leftThumbDistal", "leftIndexProximal", "leftIndexIntermediate", "leftIndexDistal",
                "leftMiddleProximal", "leftMiddleIntermediate", "leftMiddleDistal", "leftRingProximal", "leftRingIntermediate", "leftRingDistal",
                "leftLittleProximal", "leftLittleIntermediate", "leftLittleDistal",
                "rightThumbMetacarpal", "rightThumbProximal", "rightThumbDistal", "rightIndexProximal", "rightIndexIntermediate", "rightIndexDistal",
                "rightMiddleProximal", "rightMiddleIntermediate", "rightMiddleDistal", "rightRingProximal", "rightRingIntermediate", "rightRingDistal",
                "rightLittleProximal", "rightLittleIntermediate", "rightLittleDistal" };

            /** @brief 0.x 의 엄지 이름이 1.0 에서 바뀐 것입니다(0.x 이름, 1.0 이름). */
            static constexpr string_view kArrVrm0ThumbRename[][2] = {
                {     "leftThumbProximal",  "leftThumbMetacarpal"},
                { "leftThumbIntermediate",    "leftThumbProximal"},
                {    "rightThumbProximal", "rightThumbMetacarpal"},
                {"rightThumbIntermediate",   "rightThumbProximal"}
            };

            /** @brief 0.x 표정 프리셋(presetName, 소문자)의 1.0 이름입니다. `unknown` 은 프리셋이 아니다(사용자 표정). */
            static constexpr string_view kArrVrm0Preset[][2] = {
                {  "neutral",    "neutral"},
                {        "a",         "aa"},
                {        "i",         "ih"},
                {        "u",         "ou"},
                {        "e",         "ee"},
                {        "o",         "oh"},
                {    "blink",      "blink"},
                {  "blink_l",  "blinkLeft"},
                {  "blink_r", "blinkRight"},
                {      "joy",      "happy"},
                {    "angry",      "angry"},
                {   "sorrow",        "sad"},
                {      "fun",    "relaxed"},
                {   "lookup",     "lookUp"},
                { "lookdown",   "lookDown"},
                { "lookleft",   "lookLeft"},
                {"lookright",  "lookRight"}
            };

            /** @brief VRM 1.0 표정 프리셋 이름입니다. */
            static constexpr string_view kArrVrm1Preset[] = { "happy", "angry", "sad", "relaxed", "surprised", "aa", "ih", "ou", "ee", "oh",
                                                              "blink", "blinkLeft", "blinkRight", "lookUp", "lookDown", "lookLeft", "lookRight", "neutral" };

            /** @brief 오류를 짓습니다 — 대상은 `<context>: <what> <value>`(빈 칸은 뺀다). 문장은 리터럴이고 어느 원소 · 값인지는 대상에 둔다. */
            [[nodiscard]] static Error makeError( Error::Type type, const utf8* pMessage, string_view context, string_view what = {}, string_view value = {} )
            {
                Error error{ type, pMessage, context };
                if ( what.empty() == false )
                    error.appendDetail( ": " ).appendDetail( what );
                if ( value.empty() == false )
                    error.appendDetail( " " ).appendDetail( value );
                return error;
            }

            /** @brief 0.x 확장의 벡터(유니티 공간)를 엔진 공간으로 옮깁니다. z 를 뒤집어 glTF 로, X 를 뒤집어 엔진으로 간다. */
            static float3 convertVrm0Vector( const float3& value ) { return float3{ -value._x, value._y, -value._z }; }
            /** @brief 1.0 확장의 벡터(glTF 공간)를 엔진 공간으로 옮깁니다. */
            static float3 convertVrm1Vector( const float3& value ) { return float3{ -value._x, value._y, value._z }; }

            /** @brief 번호 @p value 가 [0, @p count) 안의 정수이면 돌려줍니다. 아니면 문장 @p pReason 과 `<context>: <what> <값>` 이 대상인 오류입니다. */
            [[nodiscard]] static expected<uint32> readIndex( const JSONValue& value, size_t count, string_view context, string_view what, const utf8* pReason )
            {
                const optional<uint32> index = value.read<uint32>();
                if ( index.has_value() == false || *index >= count )
                    return unexpected( makeError( Error::Type::NotFound, pReason, context, what, value.describe() ) );
                return *index;
            }

            /** @brief 노드 번호를 본 이름으로 풉니다. 번호가 아니거나 범위 밖이면 그 이유입니다. */
            [[nodiscard]] static expected<string> resolveNode( const VrmAvatarDef::GltfNames& names, const JSONValue& value, string_view context )
            {
                return readIndex( value, names._listNodeName.size(), context, "node", "is not a node of the model" ).transform( [&]( uint32 node )
                { return names._listNodeName[node]; } );
            }

            /** @brief 0.x 의 "없음" 이 -1 인 노드 필드(center · firstPersonBone)가 노드를 가리키는지 봅니다. 없거나 음수면 false 이고, 정수가 아니면 @p outbInvalid 입니다. */
            static bool isNodeReference( const JSONValue& value, bool& outbInvalid )
            {
                outbInvalid = false;
                if ( value.isValid() == false || value.isNull() )
                    return false;
                const optional<int64> node = value.read<int64>();
                outbInvalid                = node.has_value() == false;
                return node.has_value() && *node >= 0;
            }

            /** @brief 메시 번호 · 타깃 번호를 모프 타깃 이름으로 풉니다. 번호가 아니거나 범위 밖이면 그 이유입니다. */
            [[nodiscard]] static expected<string> resolveMorphTarget( const VrmAvatarDef::GltfNames& names, uint32 mesh, const JSONValue& indexValue, string_view context )
            {
                if ( mesh >= names._listMeshMorphName.size() )
                    return unexpected( makeError( Error::Type::NotFound, "is not a mesh of the model", context, "mesh", to_string( mesh ) ) );
                const vector<string>&                    listMorph = names._listMeshMorphName[mesh];
                StringBuilder<constant::buffer::kMax256> whatBuilder;
                whatBuilder.appendFormat( "mesh %# morph target", mesh );
                return readIndex( indexValue, listMorph.size(), context, whatBuilder.view(), "is not a target of the mesh" ).transform( [&]( uint32 index )
                { return listMorph[index]; } );
            }

            [[nodiscard]] static bool parseFirstPersonMode( const string& text, optional<MeshViewVisibility>& outMode )
            {
                if ( StringUtil::equals( text, "auto", TextCase::IgnoreCase ) )
                {
                    outMode = nullopt;
                    return true;
                }
                static constexpr string_view kArrName[] = { "both", "thirdPersonOnly", "firstPersonOnly" }; // 차례는 `MeshViewVisibility` 다
                for ( size_t index = 0; index < sizeof( kArrName ) / sizeof( kArrName[0] ); ++index )
                {
                    if ( StringUtil::equals( text, kArrName[index], TextCase::IgnoreCase ) )
                    {
                        outMode = static_cast<MeshViewVisibility>( index );
                        return true;
                    }
                }
                return false;
            }

            [[nodiscard]] static bool parseOverride( const JSONValue& value, VrmExpressionOverride& outOverride )
            {
                if ( value.isValid() == false )
                    return true;
                static constexpr string_view kArrName[] = { "none", "block", "blend" };
                const string                 text       = value.asString();
                for ( size_t index = 0; index < sizeof( kArrName ) / sizeof( kArrName[0] ); ++index )
                {
                    if ( text == kArrName[index] )
                    {
                        outOverride = static_cast<VrmExpressionOverride>( index );
                        return true;
                    }
                }
                return false;
            }

            /** @brief @p root 와 그 자손을 깊이 우선 순서로 모읍니다(0.x 스프링 루트 아래 흔들리는 본들). 순환은 노드 수에서 끊습니다. */
            static void collectDescendants( const VrmAvatarDef::GltfNames& names, uint32 root, vector<uint32>& outListNode )
            {
                outListNode.clear();
                vector<uint32> listStack{ root };
                while ( listStack.empty() == false && outListNode.size() < names._listNodeName.size() ) // 노드 수를 넘는 목록은 순환이다 — `<=` 는 한 칸을 더 받았다(D4-09)
                {
                    const uint32 node = listStack.back();
                    listStack.pop_back();
                    outListNode.push_back( node );
                    if ( node >= names._listNodeChild.size() )
                        continue;
                    const vector<uint32>& listChild = names._listNodeChild[node];
                    for ( size_t childIndex = listChild.size(); childIndex > 0; --childIndex )
                    {
                        if ( listChild[childIndex - 1] < names._listNodeName.size() )
                            listStack.push_back( listChild[childIndex - 1] );
                    }
                }
            }

            /** @brief 0.x 의 humanoid 를 읽습니다. */
            [[nodiscard]] static expected<void> readVrm0Humanoid( const JSONValue& humanoid, const VrmAvatarDef::GltfNames& names, VrmAvatarDef& inoutDef, vector<string>* pOutListIgnored )
            {
                // 유니티 Mecanim 근육 값(armStretch 등)은 엔진에 대응이 없어 옮기지 않는다.
                VrmKeysOnlyParams humanoidKeys;
                expected<void>    humanoidRead = ModelImportJSON::overlayExternal( humanoid, "VRM.humanoid", "VRM 0.x humanoid", humanoidKeys, pOutListIgnored,
                                                                                   { "humanBones", "armStretch", "legStretch", "upperArmTwist", "lowerArmTwist", "upperLegTwist", "lowerLegTwist",
                                                                                     "feetSpacing", "hasTranslationDoF" } );
                if ( humanoidRead.has_value() == false )
                    return humanoidRead;
                const JSONValue listBone = humanoid.get( "humanBones" );
                for ( size_t index = 0; index < listBone.size(); ++index )
                {
                    const JSONValue     entry = listBone.at( index );
                    Vrm0HumanBoneParams entryParams;
                    expected<void>      entryRead = ModelImportJSON::overlayExternal( entry, "VRM.humanoid.humanBones", "VRM 0.x humanoid", entryParams, pOutListIgnored,
                                                                                      { "node", "useDefaultValues", "min", "max", "center", "axisLength" } );
                    if ( entryRead.has_value() == false )
                        return entryRead;
                    string humanBone = entryParams._bone;
                    for ( const string_view( &arrRename )[2] : kArrVrm0ThumbRename )
                    {
                        if ( humanBone == arrRename[0] )
                        {
                            humanBone = string( arrRename[1] );
                            break;
                        }
                    }
                    if ( VectorUtil::contains( kArrHumanBone, humanBone ) == false )
                        return unexpected( makeError( Error::Type::InvalidArgument, "unknown human bone", "VRM 0.x humanoid", humanBone ) );
                    fixed_string<constant::buffer::kMax256> boneContext;
                    formatstring( boneContext, "VRM 0.x humanoid bone '%#'", humanBone );
                    const expected<string> node = resolveNode( names, entry.get( "node" ), boneContext.view() );
                    if ( node.has_value() == false )
                        return unexpected( node.error() );
                    VrmAvatarDef::HumanBone bone;
                    bone._humanBone = humanBone;
                    bone._bone      = *node;
                    inoutDef._listHumanBone.push_back( std::move( bone ) );
                }
                return {};
            }

            /** @brief 0.x 의 blendShapeMaster 를 읽습니다. */
            [[nodiscard]] static expected<void> readVrm0Expressions( const JSONValue& master, const VrmAvatarDef::GltfNames& names, VrmAvatarDef& inoutDef, vector<string>* pOutListIgnored )
            {
                VrmKeysOnlyParams masterKeys;
                expected<void>    masterRead = ModelImportJSON::overlayExternal( master, "VRM.blendShapeMaster", "VRM 0.x blendShapeMaster", masterKeys, pOutListIgnored, { "blendShapeGroups" } );
                if ( masterRead.has_value() == false )
                    return masterRead;
                const JSONValue listGroup = master.get( "blendShapeGroups" );
                for ( size_t groupIndex = 0; groupIndex < listGroup.size(); ++groupIndex )
                {
                    const JSONValue           group = listGroup.at( groupIndex );
                    Vrm0BlendShapeGroupParams groupParams;
                    expected<void>            groupRead = ModelImportJSON::overlayExternal( group, "VRM.blendShapeMaster.blendShapeGroups", "VRM 0.x blend shape group", groupParams, pOutListIgnored,
                                                                                            { "binds", "materialValues" } );
                    if ( groupRead.has_value() == false )
                        return groupRead;
                    VrmAvatarDef::Expression expression;
                    expression._name         = groupParams._name;
                    expression._bBinary      = groupParams._bIsBinary ? SW_TRUE : SW_FALSE;
                    const string& presetName = groupParams._presetName;
                    if ( presetName.empty() == false && StringUtil::equals( presetName, "unknown", TextCase::IgnoreCase ) == false )
                    {
                        bool bKnown = false;
                        for ( const string_view( &arrPreset )[2] : kArrVrm0Preset )
                        {
                            if ( StringUtil::equals( presetName, arrPreset[0], TextCase::IgnoreCase ) )
                            {
                                expression._name    = string( arrPreset[1] );
                                expression._bPreset = SW_TRUE;
                                bKnown              = true;
                                break;
                            }
                        }
                        if ( bKnown == false )
                        {
                            fixed_string<constant::buffer::kMax256> unknownContext;
                            formatstring( unknownContext, "VRM 0.x blend shape group '%#'", expression._name );
                            return unexpected( makeError( Error::Type::InvalidArgument, "unknown presetName", unknownContext.view(), presetName ) );
                        }
                    }
                    fixed_string<constant::buffer::kMax256> groupContext;
                    formatstring( groupContext, "VRM 0.x blend shape group '%#'", expression._name );
                    const JSONValue listBind = group.get( "binds" );
                    for ( size_t bindIndex = 0; bindIndex < listBind.size(); ++bindIndex )
                    {
                        const JSONValue bindValue = listBind.at( bindIndex );
                        VrmBindParams   weightParams;
                        weightParams._weight    = kVrm0FullWeight;
                        expected<void> bindRead = ModelImportJSON::overlayExternal( bindValue, "VRM.blendShapeMaster.blendShapeGroups.binds", groupContext.view(), weightParams, pOutListIgnored,
                                                                                    { "mesh", "index" } );
                        if ( bindRead.has_value() == false )
                            return bindRead;
                        const expected<uint32> mesh = readIndex( bindValue.get( "mesh" ), names._listMeshMorphName.size(), groupContext, "mesh", "is not a mesh of the model" );
                        if ( mesh.has_value() == false )
                            return unexpected( mesh.error() );
                        const expected<string> morphTarget = resolveMorphTarget( names, *mesh, bindValue.get( "index" ), groupContext );
                        if ( morphTarget.has_value() == false )
                            return unexpected( morphTarget.error() );
                        VrmAvatarDef::Expression::Bind bind;
                        bind._morphTarget = *morphTarget;
                        bind._weight      = weightParams._weight / constant::ratio::kPercent<float32>; // 0.x 는 0..100
                        expression._listBind.push_back( std::move( bind ) );
                    }
                    if ( group.get( "materialValues" ).size() > 0 )
                        ModelImportJSON::addIgnored( pOutListIgnored, "VRM.blendShapeMaster.blendShapeGroups.materialValues" );
                    inoutDef._listExpression.push_back( std::move( expression ) );
                }
                return {};
            }

            /** @brief 0.x 의 secondaryAnimation 을 읽습니다. 루트 본마다 사슬 하나입니다. */
            [[nodiscard]] static expected<void> readVrm0Springs( const JSONValue& secondary, const VrmAvatarDef::GltfNames& names, VrmAvatarDef& inoutDef, vector<string>* pOutListIgnored )
            {
                VrmKeysOnlyParams secondaryKeys;
                expected<void>    secondaryRead =
                    ModelImportJSON::overlayExternal( secondary, "VRM.secondaryAnimation", "VRM 0.x secondaryAnimation", secondaryKeys, pOutListIgnored, { "boneGroups", "colliderGroups" } );
                if ( secondaryRead.has_value() == false )
                    return secondaryRead;
                const JSONValue listColliderGroup = secondary.get( "colliderGroups" );
                for ( size_t groupIndex = 0; groupIndex < listColliderGroup.size(); ++groupIndex )
                {
                    const JSONValue                          group = listColliderGroup.at( groupIndex );
                    StringBuilder<constant::buffer::kMax256> contextBuilder;
                    contextBuilder.appendFormat( "VRM 0.x collider group %#", static_cast<uint64>( groupIndex ) );
                    const string      colliderContext = contextBuilder.toString();
                    VrmKeysOnlyParams groupKeys;
                    expected<void>    groupRead = ModelImportJSON::overlayExternal( group, "VRM.secondaryAnimation.colliderGroups", colliderContext, groupKeys, pOutListIgnored, { "node", "colliders" } );
                    if ( groupRead.has_value() == false )
                        return groupRead;
                    const expected<string> bone = resolveNode( names, group.get( "node" ), colliderContext );
                    if ( bone.has_value() == false )
                        return unexpected( bone.error() );
                    VrmAvatarDef::SpringColliderGroup        colliderGroup;
                    StringBuilder<constant::buffer::kMax256> nameBuilder;
                    nameBuilder.appendFormat( "colliderGroup%#", static_cast<uint64>( groupIndex ) );
                    colliderGroup._name               = nameBuilder.toString();
                    const JSONValue listColliderValue = group.get( "colliders" );
                    for ( size_t colliderIndex = 0; colliderIndex < listColliderValue.size(); ++colliderIndex )
                    {
                        VrmSphereParams      sphere;
                        const expected<void> read = ModelImportJSON::overlayExternal( listColliderValue.at( colliderIndex ), "VRM.secondaryAnimation.colliderGroups.colliders", colliderContext, sphere, pOutListIgnored );
                        if ( read.has_value() == false )
                            return read;
                        VrmAvatarDef::SpringCollider collider;
                        collider._bone   = *bone;
                        collider._radius = sphere._radius;
                        collider._offset = convertVrm0Vector( sphere._offset );
                        collider._tail   = collider._offset;
                        colliderGroup._listCollider.push_back( static_cast<uint32>( inoutDef._listCollider.size() ) );
                        inoutDef._listCollider.push_back( std::move( collider ) );
                    }
                    inoutDef._listColliderGroup.push_back( std::move( colliderGroup ) );
                }

                const JSONValue listBoneGroup = secondary.get( "boneGroups" );
                vector<uint32>  listChain;
                for ( size_t groupIndex = 0; groupIndex < listBoneGroup.size(); ++groupIndex )
                {
                    const JSONValue                          group = listBoneGroup.at( groupIndex );
                    StringBuilder<constant::buffer::kMax256> contextBuilder;
                    contextBuilder.appendFormat( "VRM 0.x bone group %#", static_cast<uint64>( groupIndex ) );
                    const string context = contextBuilder.toString();
                    // 키가 없으면 UniVRM 의 기본값이다. 끌림 · 충돌 반지름만 1.0 의 초기값(`VrmAvatarDef::Spring::Joint`)과 다르다. 중력 방향은 원본 공간에서 읽고 옮긴다.
                    VrmAvatarDef::Spring::Joint jointValue;
                    Vrm0BoneGroupParams         groupParams;
                    groupParams._stiffness        = jointValue._stiffness;
                    groupParams._gravityPower     = jointValue._gravityPower;
                    groupParams._gravityDirection = convertVrm0Vector( jointValue._gravityDirection );
                    groupParams._dragForce        = kVrm0DragForce;
                    groupParams._hitRadius        = kVrm0HitRadius;
                    expected<void> groupRead      = ModelImportJSON::overlayExternal( group, "VRM.secondaryAnimation.boneGroups", context, groupParams, pOutListIgnored, { "center", "bones", "colliderGroups" } );
                    if ( groupRead.has_value() == false )
                        return groupRead;
                    jointValue._stiffness        = groupParams._stiffness;
                    jointValue._gravityPower     = groupParams._gravityPower;
                    jointValue._gravityDirection = convertVrm0Vector( groupParams._gravityDirection );
                    jointValue._dragForce        = groupParams._dragForce;
                    jointValue._hitRadius        = groupParams._hitRadius;

                    string          centerBone;
                    const JSONValue center         = group.get( "center" );
                    bool            bCenterInvalid = false;
                    const bool      bHasCenter     = isNodeReference( center, bCenterInvalid );
                    if ( bCenterInvalid )
                        return unexpected( makeError( Error::Type::InvalidArgument, "the center is not a node number", context, "center", center.describe() ) );
                    if ( bHasCenter )
                    {
                        fixed_string<constant::buffer::kMax256> centerContext;
                        formatstring( centerContext, "%# center", context );
                        const expected<string> centerNode = resolveNode( names, center, centerContext );
                        if ( centerNode.has_value() == false )
                            return unexpected( centerNode.error() );
                        centerBone = *centerNode;
                    }
                    vector<uint32>  listColliderGroupIndex;
                    const JSONValue listGroupRef = group.get( "colliderGroups" );
                    for ( size_t refIndex = 0; refIndex < listGroupRef.size(); ++refIndex )
                    {
                        const expected<uint32> ref = readIndex( listGroupRef.at( refIndex ), inoutDef._listColliderGroup.size(), context, "collider group", "the collider group does not exist" );
                        if ( ref.has_value() == false )
                            return unexpected( ref.error() );
                        listColliderGroupIndex.push_back( *ref );
                    }

                    const string&   comment  = groupParams._comment;
                    const JSONValue listRoot = group.get( "bones" );
                    for ( size_t rootIndex = 0; rootIndex < listRoot.size(); ++rootIndex )
                    {
                        fixed_string<constant::buffer::kMax256> boneContext;
                        formatstring( boneContext, "%# bone", context );
                        const expected<uint32> rootNode = readIndex( listRoot.at( rootIndex ), names._listNodeName.size(), boneContext, "node", "is not a node of the model" );
                        if ( rootNode.has_value() == false )
                            return unexpected( rootNode.error() );
                        VrmAvatarDef::Spring spring;
                        spring._name = comment;
                        if ( spring._name.empty() )
                        {
                            StringBuilder<constant::buffer::kMax256> nameBuilder;
                            nameBuilder.appendFormat( "spring%#", static_cast<uint64>( groupIndex ) );
                            spring._name = nameBuilder.toString();
                        }
                        if ( listRoot.size() > 1 )
                            StringBuilder<>::appendFormatTo( spring._name, "_%#", static_cast<uint64>( rootIndex ) );
                        spring._centerBone        = centerBone;
                        spring._listColliderGroup = listColliderGroupIndex;
                        collectDescendants( names, *rootNode, listChain );
                        for ( const uint32 node : listChain )
                        {
                            VrmAvatarDef::Spring::Joint joint = jointValue;
                            joint._bone                       = names._listNodeName[node];
                            spring._listJoint.push_back( std::move( joint ) );
                        }
                        inoutDef._listSpring.push_back( std::move( spring ) );
                    }
                }
                return {};
            }

            /** @brief 0.x 의 firstPerson 을 읽습니다. 본이 없으면(-1) humanoid head 입니다. */
            [[nodiscard]] static expected<void> readVrm0FirstPerson( const JSONValue& firstPerson, const VrmAvatarDef::GltfNames& names, VrmAvatarDef& inoutDef, vector<string>* pOutListIgnored )
            {
                Vrm0FirstPersonParams firstPersonParams;
                expected<void>        firstPersonRead =
                    ModelImportJSON::overlayExternal( firstPerson, "VRM.firstPerson", "VRM 0.x firstPerson", firstPersonParams, pOutListIgnored,
                                                      { "firstPersonBone", "meshAnnotations", "lookAtTypeName", "lookAtHorizontalInner", "lookAtHorizontalOuter", "lookAtVerticalDown", "lookAtVerticalUp" } );
                if ( firstPersonRead.has_value() == false )
                    return firstPersonRead;
                const JSONValue bone         = firstPerson.get( "firstPersonBone" );
                bool            bBoneInvalid = false;
                const bool      bHasBone     = isNodeReference( bone, bBoneInvalid );
                if ( bBoneInvalid )
                    return unexpected( makeError( Error::Type::InvalidArgument, "firstPersonBone is not a node number", "VRM 0.x firstPersonBone", {}, bone.describe() ) );
                if ( bHasBone )
                {
                    const expected<string> node = resolveNode( names, bone, "VRM 0.x firstPersonBone" );
                    if ( node.has_value() == false )
                        return unexpected( node.error() );
                    inoutDef._firstPersonBone = *node;
                }
                else
                {
                    inoutDef._firstPersonBone = inoutDef.findBone( "head" );
                }
                inoutDef._firstPersonOffset    = convertVrm0Vector( firstPersonParams._firstPersonBoneOffset );
                const JSONValue listAnnotation = firstPerson.get( "meshAnnotations" );
                for ( size_t index = 0; index < listAnnotation.size(); ++index )
                {
                    const JSONValue          annotation = listAnnotation.at( index );
                    Vrm0MeshAnnotationParams annotationParams;
                    expected<void>           annotationRead =
                        ModelImportJSON::overlayExternal( annotation, "VRM.firstPerson.meshAnnotations", "VRM 0.x meshAnnotations", annotationParams, pOutListIgnored, { "mesh" } );
                    if ( annotationRead.has_value() == false )
                        return annotationRead;
                    VrmAvatarDef::FirstPersonMesh mesh;
                    const expected<uint32>        meshIndex = readIndex( annotation.get( "mesh" ), names._listMeshName.size(), "VRM 0.x meshAnnotations", "mesh", "is not a mesh of the model" );
                    if ( meshIndex.has_value() == false )
                        return unexpected( meshIndex.error() );
                    mesh._mesh         = names._listMeshName[*meshIndex];
                    const string& flag = annotationParams._firstPersonFlag;
                    if ( parseFirstPersonMode( flag, mesh._mode ) == false )
                        return unexpected( makeError( Error::Type::InvalidArgument, "unknown firstPersonFlag", "VRM 0.x meshAnnotations", flag ) );
                    inoutDef._listFirstPersonMesh.push_back( std::move( mesh ) );
                }
                if ( firstPerson.has( "lookAtTypeName" ) )
                    ModelImportJSON::addIgnored( pOutListIgnored, "VRM.firstPerson.lookAt*" );
                return {};
            }

            /** @brief 1.0 표정 하나를 읽습니다. */
            [[nodiscard]] static expected<void> readVrm1Expression( const JSONValue& value, const string& name, bool bPreset, const VrmAvatarDef::GltfNames& names, VrmAvatarDef& inoutDef,
                                                                    vector<string>* pOutListIgnored )
            {
                StringBuilder<constant::buffer::kMax256> expressionKey;
                expressionKey.appendFormat( "VRMC_vrm.expressions.%#", name );
                fixed_string<constant::buffer::kMax256> context;
                formatstring( context, "VRM 1.0 expression '%#'", name );
                Vrm1ExpressionParams expressionParams;
                expected<void>       expressionRead =
                    ModelImportJSON::overlayExternal( value, expressionKey.view(), context.view(), expressionParams, pOutListIgnored,
                                                      { "morphTargetBinds", "materialColorBinds", "textureTransformBinds", "overrideBlink", "overrideLookAt", "overrideMouth" } );
                if ( expressionRead.has_value() == false )
                    return expressionRead;
                VrmAvatarDef::Expression expression;
                expression._name      = name;
                expression._bPreset   = bPreset ? SW_TRUE : SW_FALSE;
                expression._bBinary   = expressionParams._bIsBinary ? SW_TRUE : SW_FALSE;
                const bool bOverrides = parseOverride( value.get( "overrideBlink" ), expression._overrideBlink ) &&
                                        parseOverride( value.get( "overrideLookAt" ), expression._overrideLookAt ) &&
                                        parseOverride( value.get( "overrideMouth" ), expression._overrideMouth );
                if ( bOverrides == false )
                    return unexpected( makeError( Error::Type::InvalidArgument, "override must be none, block or blend", context ) );
                const JSONValue listBind = value.get( "morphTargetBinds" );
                for ( size_t index = 0; index < listBind.size(); ++index )
                {
                    const JSONValue                          bindValue = listBind.at( index );
                    StringBuilder<constant::buffer::kMax256> bindContext;
                    bindContext.appendFormat( "VRMC_vrm.expressions.%#.morphTargetBinds", name );
                    // 적지 않은 가중치는 `VrmAvatarDef::Expression::Bind::_weight` 의 초기값(1.0 명세의 기본값)이다.
                    VrmBindParams weightParams;
                    weightParams._weight    = VrmAvatarDef::Expression::Bind{}._weight;
                    expected<void> bindRead = ModelImportJSON::overlayExternal( bindValue, bindContext.view(), context.view(), weightParams, pOutListIgnored, { "node", "index" } );
                    if ( bindRead.has_value() == false )
                        return bindRead;
                    const expected<uint32> node = readIndex( bindValue.get( "node" ), names._listNodeMesh.size(), context, "node", "is not a node of the model" );
                    if ( node.has_value() == false )
                        return unexpected( node.error() );
                    const int64 mesh = names._listNodeMesh[*node];
                    if ( mesh < 0 )
                        return unexpected( makeError( Error::Type::InvalidArgument, "the node has no mesh", context, "node", to_string( *node ) ) );
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "%# node %#", context, *node );
                    const expected<string> morphTarget = resolveMorphTarget( names, static_cast<uint32>( mesh ), bindValue.get( "index" ), textBuilder.view() );
                    if ( morphTarget.has_value() == false )
                        return unexpected( morphTarget.error() );
                    VrmAvatarDef::Expression::Bind bind;
                    bind._morphTarget = *morphTarget;
                    bind._weight      = weightParams._weight;
                    expression._listBind.push_back( std::move( bind ) );
                }
                if ( value.get( "materialColorBinds" ).size() > 0 )
                    ModelImportJSON::addIgnored( pOutListIgnored, "VRMC_vrm.expressions.materialColorBinds" );
                if ( value.get( "textureTransformBinds" ).size() > 0 )
                    ModelImportJSON::addIgnored( pOutListIgnored, "VRMC_vrm.expressions.textureTransformBinds" );
                inoutDef._listExpression.push_back( std::move( expression ) );
                return {};
            }

            /** @brief 1.0 VRMC_springBone 의 콜라이더(구 · 캡슐)를 읽습니다. */
            [[nodiscard]] static expected<void> readVrm1Colliders( const JSONValue& springBone, const VrmAvatarDef::GltfNames& names, VrmAvatarDef& inoutDef, vector<string>* pOutListIgnored )
            {
                const JSONValue listCollider = springBone.get( "colliders" );
                for ( size_t index = 0; index < listCollider.size(); ++index )
                {
                    const JSONValue                          colliderValue = listCollider.at( index );
                    StringBuilder<constant::buffer::kMax256> colliderContextBuilder;
                    colliderContextBuilder.appendFormat( "VRM 1.0 collider %#", static_cast<uint64>( index ) );
                    const string      colliderContext = colliderContextBuilder.toString();
                    const JSONValue   shape           = colliderValue.get( "shape" );
                    VrmKeysOnlyParams colliderKeys;
                    VrmKeysOnlyParams shapeKeys;
                    expected<void>    keysRead =
                        ModelImportJSON::overlayExternal( colliderValue, "VRMC_springBone.colliders", colliderContext, colliderKeys, pOutListIgnored, { "node", "shape" } ).and_then( [&]
                    { return ModelImportJSON::overlayExternal( shape, "VRMC_springBone.colliders.shape", colliderContext, shapeKeys, pOutListIgnored, { "sphere", "capsule" } ); } );
                    if ( keysRead.has_value() == false )
                        return keysRead;
                    const expected<string> node = resolveNode( names, colliderValue.get( "node" ), colliderContext );
                    if ( node.has_value() == false )
                        return unexpected( node.error() );
                    VrmAvatarDef::SpringCollider collider;
                    collider._bone          = *node;
                    const JSONValue sphere  = shape.get( "sphere" );
                    const JSONValue capsule = shape.get( "capsule" );
                    if ( sphere.isObject() )
                    {
                        VrmSphereParams      sphereParams;
                        const expected<void> read = ModelImportJSON::overlayExternal( sphere, "VRMC_springBone.colliders.shape.sphere", colliderContext, sphereParams, pOutListIgnored );
                        if ( read.has_value() == false )
                            return read;
                        collider._radius = sphereParams._radius;
                        collider._offset = convertVrm1Vector( sphereParams._offset );
                        collider._tail   = collider._offset;
                    }
                    else if ( capsule.isObject() )
                    {
                        VrmCapsuleParams     capsuleParams;
                        const expected<void> read = ModelImportJSON::overlayExternal( capsule, "VRMC_springBone.colliders.shape.capsule", colliderContext, capsuleParams, pOutListIgnored );
                        if ( read.has_value() == false )
                            return read;
                        collider._radius   = capsuleParams._radius;
                        collider._offset   = convertVrm1Vector( capsuleParams._offset );
                        collider._tail     = convertVrm1Vector( capsuleParams._tail );
                        collider._bCapsule = SW_TRUE;
                    }
                    else
                    {
                        return unexpected( makeError( Error::Type::InvalidArgument, "the collider has neither a sphere nor a capsule shape", colliderContext ) );
                    }
                    inoutDef._listCollider.push_back( std::move( collider ) );
                }
                return {};
            }

            /** @brief 1.0 VRMC_springBone 의 콜라이더 그룹을 읽습니다. 콜라이더는 앞에서 읽은 목록의 번호로 가리킵니다. */
            [[nodiscard]] static expected<void> readVrm1ColliderGroups( const JSONValue& springBone, VrmAvatarDef& inoutDef, vector<string>* pOutListIgnored )
            {
                const JSONValue listGroup = springBone.get( "colliderGroups" );
                for ( size_t index = 0; index < listGroup.size(); ++index )
                {
                    const JSONValue groupValue = listGroup.at( index );
                    VrmNamedParams  groupParams;
                    expected<void>  groupRead =
                        ModelImportJSON::overlayExternal( groupValue, "VRMC_springBone.colliderGroups", "VRM 1.0 collider group", groupParams, pOutListIgnored, { "colliders" } );
                    if ( groupRead.has_value() == false )
                        return groupRead;
                    VrmAvatarDef::SpringColliderGroup group;
                    group._name                     = groupParams._name;
                    const JSONValue listColliderRef = groupValue.get( "colliders" );
                    for ( size_t refIndex = 0; refIndex < listColliderRef.size(); ++refIndex )
                    {
                        fixed_string<constant::buffer::kMax256> groupContext;
                        formatstring( groupContext, "VRM 1.0 collider group '%#'", group._name );
                        const expected<uint32> ref =
                            readIndex( listColliderRef.at( refIndex ), inoutDef._listCollider.size(), groupContext, "collider", "the collider does not exist" );
                        if ( ref.has_value() == false )
                            return unexpected( ref.error() );
                        group._listCollider.push_back( *ref );
                    }
                    inoutDef._listColliderGroup.push_back( std::move( group ) );
                }
                return {};
            }

            /** @brief 1.0 VRMC_springBone 의 스프링(중심 · 콜라이더 그룹 · 관절)을 읽습니다. */
            [[nodiscard]] static expected<void> readVrm1SpringChains( const JSONValue& springBone, const VrmAvatarDef::GltfNames& names, VrmAvatarDef& inoutDef, vector<string>* pOutListIgnored )
            {
                const JSONValue listSpring = springBone.get( "springs" );
                for ( size_t index = 0; index < listSpring.size(); ++index )
                {
                    const JSONValue springValue = listSpring.at( index );
                    VrmNamedParams  springParams;
                    expected<void>  springRead =
                        ModelImportJSON::overlayExternal( springValue, "VRMC_springBone.springs", "VRM 1.0 spring", springParams, pOutListIgnored, { "joints", "colliderGroups", "center" } );
                    if ( springRead.has_value() == false )
                        return springRead;
                    VrmAvatarDef::Spring spring;
                    spring._name = springParams._name;
                    fixed_string<constant::buffer::kMax256> context;
                    formatstring( context, "VRM 1.0 spring '%#'", spring._name );
                    const JSONValue center = springValue.get( "center" );
                    if ( center.isValid() )
                    {
                        fixed_string<constant::buffer::kMax256> centerContext;
                        formatstring( centerContext, "%# center", context );
                        const expected<string> centerNode = resolveNode( names, center, centerContext );
                        if ( centerNode.has_value() == false )
                            return unexpected( centerNode.error() );
                        spring._centerBone = *centerNode;
                    }
                    const JSONValue listGroupRef = springValue.get( "colliderGroups" );
                    for ( size_t refIndex = 0; refIndex < listGroupRef.size(); ++refIndex )
                    {
                        const expected<uint32> ref = readIndex( listGroupRef.at( refIndex ), inoutDef._listColliderGroup.size(), context, "collider group", "the collider group does not exist" );
                        if ( ref.has_value() == false )
                            return unexpected( ref.error() );
                        spring._listColliderGroup.push_back( *ref );
                    }
                    const JSONValue listJoint = springValue.get( "joints" );
                    for ( size_t jointIndex = 0; jointIndex < listJoint.size(); ++jointIndex )
                    {
                        const JSONValue                         jointValue = listJoint.at( jointIndex );
                        fixed_string<constant::buffer::kMax256> jointContext;
                        formatstring( jointContext, "%# joint", context );
                        // 적지 않은 칸은 `VrmAvatarDef::Spring::Joint` 의 초기값(1.0 명세의 기본값)이다. 중력 방향은 원본 공간에서 읽고 옮긴다.
                        VrmAvatarDef::Spring::Joint joint;
                        Vrm1JointParams             jointParams;
                        jointParams._hitRadius        = joint._hitRadius;
                        jointParams._stiffness        = joint._stiffness;
                        jointParams._gravityPower     = joint._gravityPower;
                        jointParams._gravityDirection = convertVrm1Vector( joint._gravityDirection );
                        jointParams._dragForce        = joint._dragForce;
                        expected<void> jointRead      = ModelImportJSON::overlayExternal( jointValue, "VRMC_springBone.springs.joints", jointContext.view(), jointParams, pOutListIgnored, { "node" } );
                        if ( jointRead.has_value() == false )
                            return jointRead;
                        const expected<string> node = resolveNode( names, jointValue.get( "node" ), jointContext );
                        if ( node.has_value() == false )
                            return unexpected( node.error() );
                        joint._bone             = *node;
                        joint._hitRadius        = jointParams._hitRadius;
                        joint._stiffness        = jointParams._stiffness;
                        joint._gravityPower     = jointParams._gravityPower;
                        joint._gravityDirection = convertVrm1Vector( jointParams._gravityDirection );
                        joint._dragForce        = jointParams._dragForce;
                        spring._listJoint.push_back( std::move( joint ) );
                    }
                    inoutDef._listSpring.push_back( std::move( spring ) );
                }
                return {};
            }

            /** @brief 1.0 VRMC_springBone 을 읽습니다 — 콜라이더, 콜라이더 그룹, 스프링 순서로(뒤의 것이 앞의 번호를 가리킨다). */
            [[nodiscard]] static expected<void> readVrm1Springs( const JSONValue& springBone, const VrmAvatarDef::GltfNames& names, VrmAvatarDef& inoutDef, vector<string>* pOutListIgnored )
            {
                VrmKeysOnlyParams springBoneKeys;
                return ModelImportJSON::overlayExternal( springBone, "VRMC_springBone", "VRM 1.0 VRMC_springBone", springBoneKeys, pOutListIgnored, { "specVersion", "colliders", "colliderGroups", "springs" } )
                    .and_then( [&]
                { return readVrm1Colliders( springBone, names, inoutDef, pOutListIgnored ); } )
                    .and_then( [&]
                { return readVrm1ColliderGroups( springBone, inoutDef, pOutListIgnored ); } )
                    .and_then( [&]
                { return readVrm1SpringChains( springBone, names, inoutDef, pOutListIgnored ); } );
            }

            // 아래는 런타임 에셋 쪽이다 — 사슬 끊기, 물성 옮기기, XML 쓰기.

            /** @brief 사슬 하나와 그 물성의 원본(첫 관절)입니다. */
            struct SpringChainDesc
            {
                vector<string> _listBone;
                uint32         _springIndex{ 0 };
            };

            static const VrmAvatarDef::Expression* findExpression( const VrmAvatarDef& def, string_view name )
            {
                return VectorUtil::findBy<&VrmAvatarDef::Expression::_name>( def._listExpression, name );
            }

            static void writePose( const XMLNode& entry, string_view name, const VrmAvatarDef::Expression* pExpression )
            {
                entry.setAttribute( SW_PROPERTY_NAME_TEXT( FacialPose, _name ), name );
                const XMLNode list = entry.appendChild( SW_PROPERTY_NAME_TEXT( FacialPose, _listTarget ) );
                if ( pExpression == nullptr )
                    return;
                for ( const VrmAvatarDef::Expression::Bind& bind : pExpression->_listBind )
                {
                    const XMLNode target = list.appendChild( "FacialTargetWeight" );
                    target.setAttribute( SW_PROPERTY_NAME_TEXT( FacialTargetWeight, _target ), string_view{ bind._morphTarget } );
                    target.setAttribute( SW_PROPERTY_NAME_TEXT( FacialTargetWeight, _weight ), bind._weight );
                }
            }

            /** @brief 사슬 본 @p bone 의 관절입니다. 없으면(가지 사슬 루트가 이 스프링 밖일 때) 끝 본 @p tail 의 관절입니다 — 사슬은 관절 본으로만 만들어져 둘 중 하나는 있다. */
            static const VrmAvatarDef::Spring::Joint* findJoint( const VrmAvatarDef::Spring& spring, const string& bone, const string& tail )
            {
                const VrmAvatarDef::Spring::Joint* pTail = nullptr;
                for ( const VrmAvatarDef::Spring::Joint& joint : spring._listJoint )
                {
                    if ( joint._bone == bone )
                        return &joint;
                    if ( joint._bone == tail )
                        pTail = &joint;
                }
                return pTail;
            }

            /** @brief 스프링 하나의 관절을 스켈레톤 부모를 따라 사슬로 끊습니다. */
            static void splitSpring( const VrmAvatarDef& def, uint32 springIndex, const Skeleton& skeleton, vector<SpringChainDesc>& inoutListChain,
                                     vector<string>* pOutListIgnored )
            {
                const VrmAvatarDef::Spring& spring = def._listSpring[springIndex];
                SpringChainDesc             current;
                current._springIndex = springIndex;
                auto flush           = [&]
                {
                    if ( current._listBone.size() >= 2 )
                    {
                        inoutListChain.push_back( current );
                    }
                    else if ( current._listBone.empty() == false )
                    {
                        StringBuilder<constant::buffer::kMax256> ignoredBuilder;
                        ignoredBuilder.appendFormat( "springBone chain of one bone '%#'", current._listBone.front() );
                        ModelImportJSON::addIgnored( pOutListIgnored, ignoredBuilder.toString() );
                    }
                    current._listBone.clear();
                };
                int32 lastBone = constant::invalid_index::kInt32; // 스켈레톤의 부모 번호에서 루트의 부모(없음)
                for ( const VrmAvatarDef::Spring::Joint& joint : spring._listJoint )
                {
                    const optional<uint32> foundBone = skeleton.findBoneIndex( hashed_string( joint._bone ) );
                    if ( foundBone.has_value() == false )
                    {
                        StringBuilder<constant::buffer::kMax256> ignoredBuilder;
                        ignoredBuilder.appendFormat( "springBone joint '%#' (not a skeleton bone)", joint._bone );
                        ModelImportJSON::addIgnored( pOutListIgnored, ignoredBuilder.toString() );
                        continue;
                    }
                    const int32 bone   = static_cast<int32>( *foundBone ); // 부모 번호(int32, 루트 -1)와 견준다
                    const int32 parent = skeleton.getBone( *foundBone )._parentIndex;
                    if ( current._listBone.empty() == false && parent != lastBone )
                    {
                        // 가지 — 앞 사슬을 끝내고 이 관절의 부모(고정된 루트)에서 새 사슬을 시작한다.
                        flush();
                        if ( parent >= 0 )
                            current._listBone.push_back( string( skeleton.getBone( static_cast<uint32>( parent ) )._name.c_str() ) );
                    }
                    current._listBone.push_back( joint._bone );
                    lastBone = bone;
                }
                flush();
            }
        };
    } // namespace

    string VrmAvatarDef::findBone( string_view humanBone ) const
    {
        for ( const HumanBone& bone : _listHumanBone )
        {
            if ( bone._humanBone == humanBone )
                return bone._bone;
        }
        return {};
    }

    expected<VrmAvatarDef> VrmAvatarDef::readVrm0Avatar( const JSONValue& vrm, const GltfNames& names, vector<string>* pOutListIgnored )
    {
        using Internal = VrmAvatarDefInternal;
        VrmAvatarDef def;
        def._sourceMajorVersion          = 0;
        const JSONValue      humanoid    = vrm.get( "humanoid" );
        const JSONValue      master      = vrm.get( "blendShapeMaster" );
        const JSONValue      secondary   = vrm.get( "secondaryAnimation" );
        const JSONValue      firstPerson = vrm.get( "firstPerson" );
        VrmKeysOnlyParams    rootKeys;
        const expected<void> read =
            ModelImportJSON::overlayExternal( vrm, "VRM", "VRM 0.x", rootKeys, pOutListIgnored,
                                              { "exporterVersion", "specVersion", "meta", "humanoid", "firstPerson", "blendShapeMaster", "secondaryAnimation", "materialProperties" } )
                .and_then( [&]
        { return humanoid.isObject() ? Internal::readVrm0Humanoid( humanoid, names, def, pOutListIgnored ) : expected<void>{}; } )
                .and_then( [&]
        { return master.isObject() ? Internal::readVrm0Expressions( master, names, def, pOutListIgnored ) : expected<void>{}; } )
                .and_then( [&]
        { return secondary.isObject() ? Internal::readVrm0Springs( secondary, names, def, pOutListIgnored ) : expected<void>{}; } );
        if ( read.has_value() == false )
            return unexpected( read.error() );
        if ( firstPerson.isObject() )
        {
            const expected<void> firstPersonRead = Internal::readVrm0FirstPerson( firstPerson, names, def, pOutListIgnored );
            if ( firstPersonRead.has_value() == false )
                return unexpected( firstPersonRead.error() );
            return def;
        }
        def._firstPersonBone = def.findBone( "head" );
        return def;
    }

    expected<VrmAvatarDef> VrmAvatarDef::readVrm1Avatar( const JSONValue& vrmcVrm, const JSONValue& vrmcSpringBone, const GltfNames& names, vector<string>* pOutListIgnored )
    {
        using Internal = VrmAvatarDefInternal;
        VrmAvatarDef def;
        def._sourceMajorVersion          = 1;
        const JSONValue      humanoid    = vrmcVrm.get( "humanoid" );
        const JSONValue      expressions = vrmcVrm.get( "expressions" );
        const JSONValue      firstPerson = vrmcVrm.get( "firstPerson" );
        VrmKeysOnlyParams    keysOnly;
        const expected<void> keysRead =
            ModelImportJSON::overlayExternal( vrmcVrm, "VRMC_vrm", "VRM 1.0", keysOnly, pOutListIgnored, { "specVersion", "meta", "humanoid", "firstPerson", "lookAt", "expressions" } )
                .and_then( [&]
        { return ModelImportJSON::overlayExternal( humanoid, "VRMC_vrm.humanoid", "VRM 1.0 humanoid", keysOnly, pOutListIgnored, { "humanBones" } ); } )
                .and_then( [&]
        { return ModelImportJSON::overlayExternal( expressions, "VRMC_vrm.expressions", "VRM 1.0 expressions", keysOnly, pOutListIgnored, { "preset", "custom" } ); } )
                .and_then( [&]
        { return ModelImportJSON::overlayExternal( firstPerson, "VRMC_vrm.firstPerson", "VRM 1.0 firstPerson", keysOnly, pOutListIgnored, { "meshAnnotations" } ); } );
        if ( keysRead.has_value() == false )
            return unexpected( keysRead.error() );

        const JSONValue humanBones = humanoid.get( "humanBones" );
        for ( const string& humanBone : humanBones.getMemberNames() )
        {
            if ( VectorUtil::contains( Internal::kArrHumanBone, humanBone ) == false )
                return unexpected( Internal::makeError( Error::Type::InvalidArgument, "unknown human bone", "VRM 1.0 humanoid", humanBone ) );
            const JSONValue                          entry = humanBones.get( humanBone );
            StringBuilder<constant::buffer::kMax256> boneKey;
            boneKey.appendFormat( "VRMC_vrm.humanoid.humanBones.%#", humanBone );
            fixed_string<constant::buffer::kMax256> boneContext;
            formatstring( boneContext, "VRM 1.0 humanoid bone '%#'", humanBone );
            const expected<void> entryRead = ModelImportJSON::overlayExternal( entry, boneKey.view(), boneContext.view(), keysOnly, pOutListIgnored, { "node" } );
            if ( entryRead.has_value() == false )
                return unexpected( entryRead.error() );
            const expected<string> node = Internal::resolveNode( names, entry.get( "node" ), boneContext );
            if ( node.has_value() == false )
                return unexpected( node.error() );
            HumanBone bone;
            bone._humanBone = humanBone;
            bone._bone      = *node;
            def._listHumanBone.push_back( std::move( bone ) );
        }

        const JSONValue preset = expressions.get( "preset" );
        for ( const string& name : preset.getMemberNames() )
        {
            if ( VectorUtil::contains( Internal::kArrVrm1Preset, name ) == false )
                return unexpected( Internal::makeError( Error::Type::InvalidArgument, "unknown expression preset", "VRM 1.0 expressions", name ) );
            const expected<void> expression = Internal::readVrm1Expression( preset.get( name ), name, true, names, def, pOutListIgnored );
            if ( expression.has_value() == false )
                return unexpected( expression.error() );
        }
        const JSONValue custom = expressions.get( "custom" );
        for ( const string& name : custom.getMemberNames() )
        {
            const expected<void> expression = Internal::readVrm1Expression( custom.get( name ), name, false, names, def, pOutListIgnored );
            if ( expression.has_value() == false )
                return unexpected( expression.error() );
        }

        const JSONValue listAnnotation = firstPerson.get( "meshAnnotations" );
        for ( size_t index = 0; index < listAnnotation.size(); ++index )
        {
            const JSONValue          annotation = listAnnotation.at( index );
            Vrm1MeshAnnotationParams annotationParams;
            const expected<void>     annotationRead =
                ModelImportJSON::overlayExternal( annotation, "VRMC_vrm.firstPerson.meshAnnotations", "VRM 1.0 meshAnnotations", annotationParams, pOutListIgnored, { "node" } );
            if ( annotationRead.has_value() == false )
                return unexpected( annotationRead.error() );
            const expected<uint32> node = Internal::readIndex( annotation.get( "node" ), names._listNodeMesh.size(), "VRM 1.0 meshAnnotations", "node", "is not a node of the model" );
            if ( node.has_value() == false )
                return unexpected( node.error() );
            const int64 nodeMesh = names._listNodeMesh[*node];
            if ( nodeMesh < 0 )
                return unexpected( Internal::makeError( Error::Type::InvalidArgument, "the node has no mesh", "VRM 1.0 meshAnnotations", "node", to_string( *node ) ) );
            FirstPersonMesh mesh;
            mesh._mesh         = names._listMeshName[static_cast<size_t>( nodeMesh )];
            const string& type = annotationParams._type;
            if ( Internal::parseFirstPersonMode( type, mesh._mode ) == false )
                return unexpected( Internal::makeError( Error::Type::InvalidArgument, "unknown first person type", "VRM 1.0 meshAnnotations", type ) );
            def._listFirstPersonMesh.push_back( std::move( mesh ) );
        }

        // 1.0 의 1인칭 본은 humanoid head 이고, 눈 위치는 lookAt.offsetFromHeadBone 이다.
        const JSONValue      lookAt = vrmcVrm.get( "lookAt" );
        Vrm1LookAtParams     lookAtParams;
        const expected<void> lookAtRead = ModelImportJSON::overlayExternal( lookAt, "VRMC_vrm.lookAt", "VRM 1.0 lookAt", lookAtParams, pOutListIgnored,
                                                                            { "type", "rangeMapHorizontalInner", "rangeMapHorizontalOuter", "rangeMapVerticalDown", "rangeMapVerticalUp" } );
        if ( lookAtRead.has_value() == false )
            return unexpected( lookAtRead.error() );
        def._firstPersonBone   = def.findBone( "head" );
        def._firstPersonOffset = Internal::convertVrm1Vector( lookAtParams._offsetFromHeadBone );
        if ( lookAt.has( "type" ) )
            ModelImportJSON::addIgnored( pOutListIgnored, "VRMC_vrm.lookAt" );

        if ( vrmcSpringBone.isObject() )
        {
            const expected<void> springs = Internal::readVrm1Springs( vrmcSpringBone, names, def, pOutListIgnored );
            if ( springs.has_value() == false )
                return unexpected( springs.error() );
        }
        return def;
    }

    bool VrmAvatarDef::hasFacialRig() const
    {
        return _listExpression.empty() == false;
    }

    string VrmAvatarDef::makeFacialRigXML( vector<string>* pOutListIgnored ) const
    {
        using Internal = VrmAvatarDefInternal;
        XMLDocument   document;
        const XMLNode root = document.appendRoot( "FacialRig" );

        const XMLNode listExpression = root.appendChild( FacialRig::kExpressionListKey );
        for ( const Expression& expression : _listExpression )
        {
            Internal::writePose( listExpression.appendChild( "FacialPose" ), expression._name, &expression );
            const bool bOverrides = expression._overrideBlink != VrmExpressionOverride::None || expression._overrideLookAt != VrmExpressionOverride::None ||
                                    expression._overrideMouth != VrmExpressionOverride::None;
            if ( bOverrides )
            {
                StringBuilder<constant::buffer::kMax256> ignoredBuilder;
                ignoredBuilder.appendFormat( "expression '%#' override (blink, lookAt, mouth)", expression._name );
                ModelImportJSON::addIgnored( pOutListIgnored, ignoredBuilder.toString() );
            }
            if ( expression._bBinary != SW_FALSE )
            {
                StringBuilder<constant::buffer::kMax256> ignoredBuilder;
                ignoredBuilder.appendFormat( "expression '%#' isBinary", expression._name );
                ModelImportJSON::addIgnored( pOutListIgnored, ignoredBuilder.toString() );
            }
        }

        // 비즘 — 무음 하나와 VRM 입 모양 셋. 립싱크 표의 이름이다.
        const XMLNode listViseme = root.appendChild( FacialRig::kVisemeListKey );
        Internal::writePose( listViseme.appendChild( "FacialPose" ), kSilenceViseme, nullptr );
        for ( const VisemeMapping& mapping : kArrVisemeMapping )
        {
            const Expression* pExpression = Internal::findExpression( *this, mapping._vrmPreset );
            if ( pExpression != nullptr )
                Internal::writePose( listViseme.appendChild( "FacialPose" ), mapping._viseme, pExpression );
        }

        // 깜빡임 — blink, 없으면 blinkLeft + blinkRight 의 타깃. 얼굴 리그의 깜빡임 타깃은 가중치 1 이다.
        vector<string> listBlinkTarget;
        auto           collectBlink = [&]( string_view name )
        {
            const Expression* pExpression = Internal::findExpression( *this, name );
            if ( pExpression == nullptr )
                return;
            for ( const Expression::Bind& bind : pExpression->_listBind )
            {
                VectorUtil::addUnique( listBlinkTarget, bind._morphTarget );
                if ( MathUtil::abs( bind._weight - 1.0f ) > MathUtil::kLooseEpsilon )
                {
                    StringBuilder<constant::buffer::kMax256> ignoredBuilder;
                    ignoredBuilder.appendFormat( "expression '%#' weights (blink targets are weight 1)", name );
                    ModelImportJSON::addIgnored( pOutListIgnored, ignoredBuilder.toString() );
                }
            }
        };
        collectBlink( "blink" );
        if ( listBlinkTarget.empty() )
        {
            collectBlink( "blinkLeft" );
            collectBlink( "blinkRight" );
        }
        if ( listBlinkTarget.empty() == false )
        {
            const XMLNode blink = root.appendChild( FacialRig::kBlinkKey );
            const XMLNode list  = blink.appendChild( SW_PROPERTY_NAME_TEXT( FacialBlinkDef, _listTarget ) );
            for ( const string& target : listBlinkTarget )
            {
                (void)list.appendChild( kXMLItemTag, string_view{ target } );
            }
        }
        return document.saveToString();
    }

    bool VrmAvatarDef::hasSpringRig( const Skeleton& skeleton ) const
    {
        vector<VrmAvatarDefInternal::SpringChainDesc> listChain;
        for ( uint32 springIndex = 0; springIndex < static_cast<uint32>( _listSpring.size() ); ++springIndex )
        {
            VrmAvatarDefInternal::splitSpring( *this, springIndex, skeleton, listChain, nullptr );
        }
        return listChain.empty() == false;
    }

    string VrmAvatarDef::makeSpringRigXML( const Skeleton& skeleton, vector<string>* pOutListIgnored ) const
    {
        using Internal = VrmAvatarDefInternal;
        vector<Internal::SpringChainDesc> listChain;
        for ( uint32 springIndex = 0; springIndex < static_cast<uint32>( _listSpring.size() ); ++springIndex )
        {
            Internal::splitSpring( *this, springIndex, skeleton, listChain, pOutListIgnored );
        }

        // 물성 옮기기의 스텝은 리그 사슬의 고정 스텝 기본값 하나다(RigSpringSettings).
        const float32 step = RigSpringSettings{}._fixedStep.toSecondsFloat32();
        XMLDocument   document;
        const XMLNode root           = document.appendRoot( "RigAsset" );
        const XMLNode nodes          = root.appendChild( RigAssetRootParams::kNodesElement );
        uint32        previousSpring = MathUtil::kMaxUInt32;
        uint32        partIndex      = 0;
        for ( const Internal::SpringChainDesc& chain : listChain )
        {
            const Spring& spring = _listSpring[chain._springIndex];
            partIndex            = ( chain._springIndex == previousSpring ) ? partIndex + 1 : 0;
            previousSpring       = chain._springIndex;

            if ( spring._centerBone.empty() == false )
            {
                StringBuilder<constant::buffer::kMax256> ignoredBuilder;
                ignoredBuilder.appendFormat( "springBone '%#' center", spring._name );
                ModelImportJSON::addIgnored( pOutListIgnored, ignoredBuilder.toString() );
            }

            // 사슬 본마다 관절이 있어야 아래 역참조가 선다. 공개 구조체라 손으로 채운 값은 읽기 검증을 지나지 않는다(D4-09) — 없으면 그 사슬을 넣지 않고 알린다.
            bool bJointsFound = true;
            for ( size_t boneIndex = 0; boneIndex + 1 < chain._listBone.size(); ++boneIndex )
            {
                bJointsFound = bJointsFound && Internal::findJoint( spring, chain._listBone[boneIndex], chain._listBone[boneIndex + 1] ) != nullptr;
            }
            if ( bJointsFound == false )
            {
                StringBuilder<constant::buffer::kMax256> ignoredBuilder;
                ignoredBuilder.appendFormat( "springBone '%#' chain from '%#' (a bone has no joint)", spring._name, chain._listBone.front() );
                ModelImportJSON::addIgnored( pOutListIgnored, ignoredBuilder.toString() );
                continue;
            }
            RigSpringChainParams chainParams;
            chainParams._type = hashed_string( "SpringChain" );
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "Spring%#", chain._springIndex );
            if ( partIndex > 0 )
                textBuilder.appendFormat( "_%#", partIndex );
            chainParams._name = hashed_string( textBuilder.view() );
            // VRM(three-vrm VRMSpringBoneJoint.update) 의 한 프레임: 다음 끝 = 끝 + (끝 − 이전 끝) × (1 − dragForce) + 뼈 방향 × stiffness × dt + gravityDir × gravityPower × dt,
            // 그 뒤 길이를 맞추고 충돌체(hitRadius + 반지름)에서 밀어낸다. 리그 사슬의 고정 스텝과 항마다 같다 — 감쇠 = dragForce, axis_pull = stiffness(m/s),
            // 중력 가속도 = gravityDir × gravityPower ÷ 스텝(스텝마다 가속도 × 스텝² = gravityPower × 스텝), 비율 당김(stiffness) 은 0, 반지름 = hitRadius.
            // 관절 j(본 j, 끝은 본 j + 1)의 값이 입자 j + 1 이다 — 사슬 본 k 의 관절 값이 joints[k] 다. 가지에서 새로 시작한 사슬의 루트(부모 본)는 이 스프링의 관절이다.
            const Spring::Joint& first = *Internal::findJoint( spring, chain._listBone[0], chain._listBone[1] );
            RigSpringSettings    chainSpring;
            chainSpring._stiffness      = 0.0f;
            chainSpring._axisPull       = first._stiffness;
            chainSpring._damping        = MathUtil::saturate( first._dragForce );
            chainSpring._particleRadius = first._hitRadius;
            chainParams._gravity        = first._gravityDirection * ( first._gravityPower / step );
            for ( const string& bone : chain._listBone )
            {
                chainParams._listBone.emplace_back( string_view{ bone } );
            }
            for ( size_t boneIndex = 0; boneIndex + 1 < chain._listBone.size(); ++boneIndex )
            {
                const Spring::Joint&  joint       = *Internal::findJoint( spring, chain._listBone[boneIndex], chain._listBone[boneIndex + 1] );
                RigSpringJointParams& jointParams = chainParams._listJoint.emplace_back();
                jointParams._stiffness            = 0.0f;
                jointParams._axisPull             = joint._stiffness;
                jointParams._damping              = MathUtil::saturate( joint._dragForce );
                jointParams._gravity              = joint._gravityDirection * ( joint._gravityPower / step );
                jointParams._radius               = joint._hitRadius;
            }

            vector<uint32> listCollider;
            for ( const uint32 groupIndex : spring._listColliderGroup )
            {
                if ( groupIndex >= _listColliderGroup.size() )
                {
                    StringBuilder<constant::buffer::kMax256> ignoredBuilder;
                    ignoredBuilder.appendFormat( "springBone '%#' collider group %# (out of range)", spring._name, groupIndex );
                    ModelImportJSON::addIgnored( pOutListIgnored, ignoredBuilder.toString() );
                    continue;
                }
                for ( const uint32 colliderIndex : _listColliderGroup[groupIndex]._listCollider )
                {
                    VectorUtil::addUnique( listCollider, colliderIndex );
                }
            }
            for ( const uint32 colliderIndex : listCollider )
            {
                if ( colliderIndex >= _listCollider.size() )
                {
                    StringBuilder<constant::buffer::kMax256> ignoredBuilder;
                    ignoredBuilder.appendFormat( "springBone '%#' collider %# (out of range)", spring._name, colliderIndex );
                    ModelImportJSON::addIgnored( pOutListIgnored, ignoredBuilder.toString() );
                    continue;
                }
                const SpringCollider& collider = _listCollider[colliderIndex];
                if ( skeleton.findBoneIndex( hashed_string( collider._bone ) ).has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> ignoredBuilder;
                    ignoredBuilder.appendFormat( "springBone collider on '%#' (not a skeleton bone)", collider._bone );
                    ModelImportJSON::addIgnored( pOutListIgnored, ignoredBuilder.toString() );
                    continue;
                }
                const bool               bCapsule       = collider._bCapsule != SW_FALSE;
                RigSpringColliderParams& colliderParams = chainParams._listCollider.emplace_back();
                colliderParams._boneName                = hashed_string( collider._bone );
                colliderParams._shape                   = bCapsule ? RigSpringColliderShape::Capsule : RigSpringColliderShape::Sphere;
                colliderParams._pointA                  = collider._offset;
                colliderParams._pointB                  = bCapsule ? collider._tail : float3{};
                colliderParams._radius                  = collider._radius;
            }
            const XMLNode node = nodes.appendChild( kXMLItemTag );
            XMLFields::writeProperties( node, chainParams );
            XMLFields::writeProperties( node, chainSpring );
        }
        return document.saveToString();
    }
} // namespace sw::editor

#include "VrmAvatarDef.cpp.gen.inl"
