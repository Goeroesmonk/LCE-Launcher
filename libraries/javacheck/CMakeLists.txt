cmake_minimum_required(VERSION 3.15)
project(launcher Java)
find_package(Java 1.7 REQUIRED COMPONENTS Development)

include(UseJava)
set(CMAKE_JAVA_JAR_ENTRY_POINT JavaCheck)
# JDK 20+ can no longer target Java 7
if(Java_VERSION VERSION_GREATER_EQUAL 20)
    set(LAUNCHER_JAVA_TARGET 8)
else()
    set(LAUNCHER_JAVA_TARGET 7)
endif()
set(CMAKE_JAVA_COMPILE_FLAGS -target ${LAUNCHER_JAVA_TARGET} -source ${LAUNCHER_JAVA_TARGET} -Xlint:deprecation -Xlint:unchecked)

set(SRC
    JavaCheck.java
)

add_jar(JavaCheck ${SRC})
install_jar(JavaCheck "${JARS_DEST_DIR}")
