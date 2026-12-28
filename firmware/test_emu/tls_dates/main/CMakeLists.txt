# CERTS_DIR: where run.sh made the certificates of this run (they are never kept in the source).
idf_component_register(SRCS "main.c" INCLUDE_DIRS "${CERTS_DIR}" PRIV_REQUIRES mbedtls esp_timer)
target_add_binary_data(${COMPONENT_LIB} "${CERTS_DIR}/test_bundle" BINARY)
