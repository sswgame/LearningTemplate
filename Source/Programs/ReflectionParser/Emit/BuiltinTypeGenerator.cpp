#include "pch.h"

#include "Programs/ReflectionParser/Emit/BuiltinTypeGenerator.h"

#include "Core/String/StringBuilder.h"

#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    string BuiltinTypeGenerator::makeReflectBuiltinsText( const string_view moduleName )
    {
        const vector<ParserSession::BuiltinTypeRegistration> listRegistration = ParserSession::collectBuiltinTypeRegistrations();
        CodeEmitBuffer                                       out;
        out.appendFormat( "%#\n// Source: %#\n\n", sw::config::kTextReflectionBanner, sw::config::kFileReflectBuiltins );
        out.append( "#include \"pch.h\"\n"
                    "#include \"Core/Container/SlotHandle.h\"\n"
                    "#include \"Core/Time/Duration.h\"\n"
                    "#include \"Core/Math/Color.h\"\n"
                    "#include \"Core/Math/PackedValues.h\"\n"
                    "#include \"Core/String/Name/TagID.h\"\n"
                    "#include \"Core/Time/TimePoint.h\"\n"
                    "#include \"Foundation/Base/ComponentHandle.h\"\n"
                    "#include \"Foundation/Base/GameObjectHandle.h\"\n" );
        out.append( emitdirective::kFoundationIncludeLine );
        out.append( emitdirective::kEngineIncludeLine );
        out.append( "\nnamespace sw::generated\n"
                    "{\n" );
        for ( const ParserSession::BuiltinTypeRegistration& registration : listRegistration )
        {
            const string_view                         canonical = registration._canonical;
            StringBuilder<constant::buffer::kMax1024> aliasTable;
            for ( const string& alias : registration._listAlias )
            {
                aliasTable.appendFormat( "%#\"%#\"", aliasTable.size() > 0 ? ", " : "\t\tstatic constexpr const ::utf8* kArrAlias[] = { ", alias );
            }
            const bool bAlias = aliasTable.size() > 0;
            if ( bAlias )
                aliasTable.append( " };\n" );

            out.appendFormat( "\t// --- %# ---\n\tstatic const ::sw::TypeDesc& getBuiltin_%#Desc()\n\t{\n%#", canonical, canonical, aliasTable.view() );
            out.appendFormat( "\t\tstatic constexpr ::sw::TypeDesc kType = ::sw::TypeDesc::makePrimitive( \"%#\", \"%#\", sizeof( %# ) )%#;\n\t\treturn kType;\n\t}\n", canonical, moduleName,
                              registration._cppType, bAlias ? ".withAliases( kArrAlias )" : "" );
            out.appendFormat( "\tstatic ::sw::TypeAutoRegister s_Builtin_%#_autoRegister{ &getBuiltin_%#Desc };\n\n", canonical, canonical );
        }
        out.appendFormat( "\tvoid forceLinkBuiltinTypes();\n"
                          "\tvoid forceLinkBuiltinTypes()\n"
                          "\t{\n"
                          "\t\tvolatile const void* pAnchor = &s_Builtin_%#_autoRegister;\n"
                          "\t\t(void)pAnchor;\n"
                          "\t}\n"
                          "} // namespace sw::generated\n",
                          listRegistration.front()._canonical );
        return out.toString();
    }
} // namespace sw
