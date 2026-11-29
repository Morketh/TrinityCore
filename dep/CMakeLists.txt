# This file is part of the TrinityCore Project. See AUTHORS file for Copyright information
#
# This file is free software; as a special exception the author gives
# unlimited permission to copy and/or distribute it, with or without
# modifications, as long as this notice is preserved.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY, to the extent permitted by law; without even the
# implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

add_subdirectory(threads)

if(SERVERS OR TOOLS)
  add_subdirectory(zlib)
  add_subdirectory(fmt)
  add_subdirectory(SFMT)
  add_subdirectory(openssl)
  add_subdirectory(jemalloc)
endif()

# The boost/g3d/detour stack is consumed by the server core and by the
# extraction tools. The standalone BFA tools do not use it, so it is gated:
# with SERVERS=0 and TOOLS_EXTRACTORS=0 the tools build without it.
if(SERVERS OR (TOOLS AND TOOLS_EXTRACTORS))
  add_subdirectory(boost)
  add_subdirectory(process)
  add_subdirectory(g3dlite)
  add_subdirectory(recastnavigation)
  add_subdirectory(utf8cpp)
  add_subdirectory(valgrind)
endif()

if(SERVERS)
  add_subdirectory(mysql)
  add_subdirectory(readline)
  add_subdirectory(gsoap)
  add_subdirectory(rapidjson)
  add_subdirectory(efsw)
  add_subdirectory(protobuf)
endif()

if(TOOLS AND TOOLS_EXTRACTORS)
  add_subdirectory(bzip2)
  add_subdirectory(CascLib)
endif()
