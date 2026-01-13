# 将当前目录下的所有源文件存入SRC_LIST
aux_source_directory(. SRC_LIST)

# 生成静态库
add_library(netlib ${SRC_LIST})