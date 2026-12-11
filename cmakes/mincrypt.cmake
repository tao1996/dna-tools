set(mincrypt_dir ${CMAKE_SOURCE_DIR}/platform/system/mincrypt)

add_library(mincrypt
        ${mincrypt_dir}/dsa_sig.c
        ${mincrypt_dir}/p256.c
        ${mincrypt_dir}/p256.c
        ${mincrypt_dir}/p256_ec.c
        ${mincrypt_dir}/p256_ecdsa.c
        ${mincrypt_dir}/rsa.c
        ${mincrypt_dir}/sha.c
        ${mincrypt_dir}/sha256.c)

target_include_directories(mincrypt PRIVATE
        ${mincrypt_dir}/include)