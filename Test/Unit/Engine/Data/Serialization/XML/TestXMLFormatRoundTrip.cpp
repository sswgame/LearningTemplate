// XMLFormatRoundTripTest — 엔진의 XML 형식(칸 구조체)마다 견본 한 줄을 읽고 쓰고 다시 읽는다(nogpu). 로더와 저장이 같은 칸 표(`PROPERTY`)를 지나는지 형식마다 본다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectedInstance.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestXMLFormatRoundTrip )

namespace
{
    /** @brief 형식 하나의 견본입니다. 필수가 아닌 칸은 모두 기본값과 다른 값으로 적습니다(기본값은 쓰기가 생략해 꼴이 달라진다). */
    struct FormatSample
    {
        const utf8* _pTypeName;
        const utf8* _pXML;
    };

    const FormatSample kArrFormatSample[] = {
        { "sw::RigTargetListParams", R"(<targets><item name="a" bone="hand" translation="1, 2, 3" rotation="10, 20, 30"/><item name="b" trace_from="hand" trace_direction="0, 0, 1" trace_distance="2" surface_offset="0.5" blend_speed="4"/><item name="c" skeletalMesh="weapon" socket="grip" space="hand"/><item name="d" object="door"/><item name="e" point="true"/></targets>)" },
        { "sw::RigConstraintParams", R"(<item type="T" name="n" weight="0.5" weight_curve="curve" weight_slot="slot" max_lod="2" enabled="false" bone="hand" target="t" maintain_offset="true"/>)" },
        { "sw::RigCopyTransformParams", R"(<item type="T" name="n" bone="hand" target="t" position="false" rotation="false"/>)" },
        { "sw::RigParentSwitchParams", R"(<item type="T" name="n" bone="hand" initial="1" settle="0.25"><parents><item>a</item><item>b</item></parents></item>)" },
        { "sw::RigDistanceParams", R"(<item type="T" name="n" bone="hand" target="t" min="0.5" max="2"/>)" },
        { "sw::RigLimitRotationParams", R"(<item type="T" name="n" bone="hand" min_degrees="-10, -20, -30" max_degrees="10, 20, 30"/>)" },
        { "sw::RigTwistDistributionParams", R"(<item type="T" name="n" source="hand" axis="1, 0, 0"><bones><item bone="a" weight="0.5"/></bones></item>)" },
        { "sw::RigScaleBoneParams", R"(<item type="T" name="n" bone="hand" scale="2, 2, 2"/>)" },
        { "sw::RigTwoBoneIKParams", R"(<item type="T" name="n" root="a" mid="b" end="c" target="t" pole="p" match_rotation="true" keep_end_rotation="false"/>)" },
        { "sw::RigLimbSolveParams", R"(<item bend_direction="0, 0, 1" soft_ratio="0.75"/>)" },
        { "sw::RigChainIKParams", R"(<item type="T" name="n" target="t" iterations="7" tolerance="0.25" match_rotation="true"><bones><item>a</item><item>b</item></bones><limits><item bone="a" type="Cone" swing_degrees="40" twist_degrees="20" axis="0, 1, 0" min_degrees="-30" max_degrees="60"/></limits></item>)" },
        { "sw::RigCCDChainParams", R"(<item type="T" name="n" target="t" max_step_degrees="15"><bones><item>a</item></bones></item>)" },
        { "sw::RigAimParams", R"(<item type="T" name="n" bone="head" target="t" aim_axis="0, 1, 0" max_degrees="60" aim_axis_in_model="true" offset="0, 0.5, 0" up_axis="1, 0, 0"><chain><item bone="neck" weight="0.5" max_degrees="30"/></chain></item>)" },
        { "sw::RigFootPlacementParams", R"(<item type="T" name="n" pelvis="hips" trace_up="1" trace_down="1" max_pelvis_drop="0.25" max_raise="0.25" interp_speed="5" align_to_normal="false" max_align_degrees="45" high_step_gain="2"><feet><item root="a" mid="b" end="c"/></feet></item>)" },
        { "sw::RigStrideWarpingParams", R"(<item type="T" name="n" pelvis="hips" min_scale="0.5" max_scale="2" max_pelvis_drop="0.25"><feet><item root="a" mid="b" end="c"/></feet></item>)" },
        { "sw::RigFullBodyIKParams", R"(<item type="T" name="n" pelvis="hips" max_pelvis_offset="0.5" pelvis_iterations="2" iterations="7" tolerance="0.25"><chains><item target="t" weight="0.5" match_rotation="true"><bones><item>a</item></bones></item></chains></item>)" },
        { "sw::RigSpringChainParams", R"(<item type="T" name="n" use_shared_colliders="true" gravity="0, -1, 0"><bones><item>a</item><item>b</item></bones><colliders><item a="1, 0, 0" b="0, 1, 0" radius="0.5" shape="Capsule" bone="hips"/><item radius="0.5" shape="Sphere" target="t"/></colliders><joints><item gravity="0, -2, 0" stiffness="0.5" axis_pull="1" damping="0.5" radius="0.25"/></joints></item>)" },
        { "sw::RigSpringSettings", R"(<item gravity_scale="0.5" stiffness="0.5" axis_pull="1" damping="0.5" particle_radius="0.25" fixedStep="0.125" teleport_distance="2" max_substeps="2"/>)" },
        { "sw::RigJiggleNodeParams", R"(<item type="T" name="n" group="chest" use_shared_colliders="true"><bones><item>a</item></bones></item>)" },
        { "sw::RigPoseDriverParams", R"(<item type="T" name="n" driver="arm" radius_degrees="30" weight_threshold="0.25"><poses><item name="up" rotation="10, 20, 30"><morphs><item morph="m" weight="0.5"/></morphs><bones><item bone="a" rotation="5, 6, 7" translation="1, 2, 3"/></bones></item></poses></item>)" },
        { "sw::AnimationNotifyEntryHead", R"(<Notify name="step" handler="PlaySound" sound="footstep" volume="0.5"/>)" },
        { "sw::SocketKindsRootParams", R"(<SocketKinds><Kind name="hand"/><Kind name="back"/></SocketKinds>)" },
        { "sw::SocketSetRootParams", R"(<SocketSet><VirtualBone name="v" from="a" to="b" weight="0.25"/><Socket name="grip" parent="hand" kind="weapon" translation="1, 2, 3" rotation="10, 20, 30" scale="2, 2, 2" preview="sword" fallback="a; b" anchor="Surface"/><Socket name="bare"/></SocketSet>)" },
        { "sw::FitTablesRootParams", R"(<FitTables><Layer name="shirt" order="2"/><Region name="arm" group="upper" bones="a; b" minWeight="0.25"/><Profile name="cloth" rigidity="0.5" shrinkStrength="0.5" pushDistance="0.25" falloffWidth="0.25" coverageDistance="0.25"/><Interaction inner="shirt" outer="coat" operator="shrink" args="depth:1; width:2"/></FitTables>)" },
        { "sw::CharacterLODSettings", R"(<CharacterLOD><Level triangle_ratio="0.5" max_error="0.25" lock_border="true" permissive="true" prune="true"/></CharacterLOD>)" },
        { "sw::PairedAnimationRootParams", R"(<PairedAnimation duration="2"/>)" },
        { "sw::PairedAnimationRoleDef", R"(<Role name="attacker" clip="throw" exitState="idle" offset="1, 0, 0" yaw="90" start="0.5" enterBlend="0.25" exitBlend="0.25" warpEnd="0.5" maxAlignDistance="2" align="Warp" required="true" anchor="true"/>)" },
        { "sw::PairedAnimationNotifyDef", R"(<Notify name="hit" role="attacker" time="0.5"/>)" },
        { "sw::PairedAnimationSelectDef", R"(<Select role="attacker" minAngle="-45" maxAngle="45" maxDistance="2"/>)" },
        { "sw::UserSettingsSchemaRootParams", R"(<UserSettings owner="Engine" version="3"/>)" },
        { "sw::UserSettingCategoryDef", R"(<Category id="video" text="settings.video"/>)" },
        { "sw::UserSettingDef", R"(<Setting id="scale" category="video" text="a" description="b" default="1" optionsFrom="provider" target="gv_scale" param="p" platforms="Windows; Linux" action="act" context="ctx" min="0.5" max="2" step="0.25" confirm="10" bindIndex="1" type="Float" apply="Immediate" targetKind="GlobalVariable"><Option value="1" text="c" targetValue="x"/><EnabledWhen setting="other" value="1" notEqual="true"/></Setting>)" },
        { "sw::ScalabilityGroupDef", R"(<ScalabilityGroup setting="quality" custom="Custom" autoDetectFallback="Low"><Preset name="Low"><Value setting="shadow" value="1"/></Preset><AutoDetect preset="Low" minCores="2" minMemoryMb="3" minGPUMemoryMb="4" platform="Windows" requireNativeBindless="true" requireMultiDrawIndirect="true" requireGPUCulling="true"/></ScalabilityGroup>)" },
        { "sw::UserSettingsUpgradeStep", R"(<Upgrade key="volume" to="audio.volume" valueFrom="a" valueTo="b" scale="0.5" version="1" op="Scale"/>)" },
        { "sw::UserSettingOverrideDef", R"(<Override setting="scale" hidden="true" min="1" max="2"/>)" },
        { "sw::LocalizationProject", R"(<LocalizationProject name="game" sourceCulture="en"><cultures><item>ko</item></cultures><stagedCultures><item>ja</item></stagedCultures><stringTables><item>ui</item></stringTables><codeRoots><item>Source</item></codeRoots><assetRoots><item>game/test</item></assetRoots><assetRules><rule files=".items.xml" attribute="name" context="Item name" kind="Key"><elements><item>Item</item></elements></rule></assetRules><dependencies><item>engine/test</item></dependencies></LocalizationProject>)" },
        { "sw::LocalizationItemDef", R"(<item>Hello world</item>)" },
        { "sw::SourceTextEntryDef", R"(<entry key="a" source="Hello" context="menu" comment="note" maxLength="8"/>)" },
        { "sw::TranslationEntryDef", R"(<entry key="a" text="Hello" sourceHash="1f" review="true" translatorComment="note"/>)" },
        { "sw::UIDocumentElementDef", R"(<Text class="title" width="10">Hello world</Text>)" },
        { "sw::UIStyleVariableDef", R"(<Variable _name="gap" _value="4"/>)" },
        { "sw::UIStyleTypeVariationDef", R"(<TypeVariation _name="Big" _extends="Button"/>)" },
        { "sw::UIStyleRuleDef", R"(<Rule _selector="Button" color="red" width="10"/>)" },
        { "sw::UIStyleNestedDef", R"(<Hover color="blue"/>)" },
        { "sw::TileMapHeaderParams", R"(<TileMap name="town" width="4" height="3"/>)" },
        { "sw::TileSpawnParams", R"(<spawn x="2" y="1"/>)" },
        { "sw::TileWarpParams", R"(<warp x="1" y="2" map="cave" tx="3" ty="4" pair="p"/>)" },
        { "sw::TileCellListParams", R"(<cells>1; 2; 3</cells>)" },
        { "sw::TileDataLayerParams", R"(<layer name="cost" default="1">1; 2; 3</layer>)" },
        { "sw::TileCellParams", R"(<t h="1" atlas="2" tr="3" tg="4" tb="5" block="1">7</t>)" },
        { "sw::TileSetRootParams", R"(<TileSet name="ground" columns="2" rows="3" tileSize="2"/>)" },
        { "sw::TileBrushParams", R"(<Tile name="water" cell="3" frames="1; 2" fps="4" solid="true" navCost="5" outside="edge"/>)" },
        { "sw::TileRuleParams", R"(<Rule pattern=".x. x.x .x." cell="1" frames="1; 2" fps="4"/>)" },
    };

    /** @brief 원소의 꼴(이름 · 속성 이름 · 본문이 있는지 · 자식)을 글 하나로 만듭니다. 칸 차례와 값의 표기는 견주지 않게 이름순으로 잇습니다. */
    sw::string describeShape( const sw::XMLNode& node )
    {
        sw::vector<sw::string> listPart;
        for ( sw::XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            listPart.push_back( sw::string( "@" ) + attribute.getName() );
        }
        if ( sw::StringUtil::trim( node.getText() ).empty() == false )
            listPart.push_back( "#text" );
        for ( const sw::XMLNode child : node.children() )
        {
            if ( child.isElement() )
                listPart.push_back( describeShape( child ) );
        }
        sw::VectorUtil::sort( listPart );
        return sw::string( "<" ) + node.getName() + " " + sw::StringUtil::join( listPart, " " ) + ">";
    }

    /** @brief @p node 를 형식 @p typeInfo 로 읽어 새 원소에 다시 쓴 문서의 글입니다. 읽기 오류는 @p context 에 적힙니다. 쓴 원소의 꼴은 @p outShape 입니다. */
    sw::string rewrite( const sw::XMLNode& node, const sw::TypeInfo& typeInfo, sw::ValidationContext& context, sw::string& outShape )
    {
        const sw::ReflectedInstance instance = sw::ReflectedInstance::create( typeInfo );
        const sw::ReflectedInstance defaults = sw::ReflectedInstance::create( typeInfo );
        const bool                  bCreated = instance.isValid() && defaults.isValid();
        SW_EXPECT_TRUE_MSG( bCreated, typeInfo._name.c_str() );
        if ( bCreated == false )
            return {};
        const bool bRead = sw::XMLFields::readProperties( node, instance.get(), defaults.get(), typeInfo, context );
        SW_EXPECT_TRUE_MSG( bRead, context.joinMessages().c_str() );
        sw::XMLDocument   written;
        const sw::XMLNode root = written.appendRoot( node.getName() );
        sw::XMLFields::writeProperties( root, instance.get(), defaults.get(), typeInfo );
        outShape = describeShape( root );
        return written.saveToString();
    }
} // namespace

/**
 * @brief [XMLFormatRoundTripTest] 견본을 읽어 쓴 원소는 견본과 꼴이 같고(적은 칸이 빠지지도 늘지도 않는다), 그 글을 다시 읽어 쓰면 값까지 같다
 * @details 형식은 이름으로 찾는다 — 공개 헤더에 없는 칸 구조체(카탈로그 .cpp 안의 줄)도 같은 표로 본다. 결함이면 읽는 칸을 쓰기가 잃거나 쓴 값을 읽기가 못 받는다.
 */
SW_TEST_CASE_EACH( XMLFormatRoundTripTest, SampleSurvivesRewrite, kArrFormatSample )
{
    const sw::TypeInfo* const pType = sw::engine::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( param._pTypeName ) );
    SW_REQUIRE_TRUE_MSG( pType != nullptr, param._pTypeName );
    sw::XMLDocument sample;
    SW_REQUIRE_TRUE_MSG( sample.parse( param._pXML ), param._pTypeName );

    sw::ValidationContext context( param._pTypeName );
    sw::string            writtenShape;
    const sw::string      written = rewrite( sample.getRoot(), *pType, context, writtenShape );
    SW_EXPECT_EQUAL( describeShape( sample.getRoot() ), writtenShape );

    sw::XMLDocument reread;
    SW_REQUIRE_TRUE_MSG( reread.parse( written ), written.c_str() );
    sw::string rewrittenShape;
    SW_EXPECT_EQUAL( written, rewrite( reread.getRoot(), *pType, context, rewrittenShape ) );
    SW_EXPECT_EQUAL( writtenShape, rewrittenShape );
}

SW_TEST_FILE_END()
