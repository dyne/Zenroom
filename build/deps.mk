# hard-code build information
.c.o:
	$(zenroom_cc) \
	$(cflags) \
	-c $< -o $@ \
	-DVERSION=\"${VERSION}\" \
	-DCURRENT_YEAR=\"${CURRENT_YEAR}\" \
	-DCOMMIT=\"${COMMIT}\" \
	-DBRANCH=\"${BRANCH}\" \
	-DCFLAGS="${cflags}"

embed-lua: lua_embed_opts := $(if ${COMPILE_LUA}, compile)
embed-lua:
	@echo "Embedding all files in src/lua"
	LUA_EMBED_EXCLUDES="${LUA_EMBED_EXCLUDES}" \
	./build/embed-lualibs ${lua_embed_opts}
	@echo "File generated: src/lualibs_detected.c"

src/zen_ecdh_factory.c:
	${pwd}/build/codegen_ecdh_factory.sh ${ecdh_curve}

src/zen_ecp_factory.c:
	${pwd}/build/codegen_ecp_factory.sh ${ecp_curve}

src/zen_big_factory.c:
	${pwd}/build/codegen_ecp_factory.sh ${ecp_curve}

apply-patches: src/zen_ecdh_factory.c src/zen_ecp_factory.c src/zen_big_factory.c

.PHONY: lua54
lua54: ${luasrc}/liblua.a

${luasrc}/liblua.a: $(wildcard ${luasrc}/*.c ${luasrc}/*.h) ${luasrc}/Makefile
	CC="${lua_cc}" CFLAGS="${cflags} ${lua_cflags}" \
	LDFLAGS="${ldflags}" AR="${ar}" RANLIB=${ranlib} \
	$(MAKE) -C ${pwd}/lib/lua54/src liblua.a

.PHONY: milagro
milagro:
	@echo "-- Building milagro (${system})"
	if ! [ -r ${pwd}/lib/milagro-crypto-c/build/CMakeCache.txt ]; then \
		cd ${pwd}/lib/milagro-crypto-c && \
		mkdir -p build && \
		cd build && \
		CC=${cc} LD=${ld} AR=${ar} \
		cmake ../ -DCMAKE_C_FLAGS="${cflags}" -DCMAKE_SYSTEM_NAME="${system}" \
		-DCMAKE_AR=${ar} -DCMAKE_C_COMPILER=${cc} ${milagro_cmake_flags} -DBUILD_TESTING=OFF; \
	fi
	RANLIB=${ranlib} LD=${ld} $(MAKE) -C ${pwd}/lib/milagro-crypto-c/build

quantum-proof:
	$(info -- Building Quantum-Proof libs)
	CC="${quantum_proof_cc}" \
	LD=${ld} \
	AR=${ar} \
	RANLIB=${ranlib} \
	CFLAGS="${quantum_proof_cflags} ${cflags}" \
	LDFLAGS="${ldflags}" \
	${MAKE} -C ${pwd}/lib/pqclean

longfellow-zk:
	$(info -- Building Longfellow Zero-Knowledge lib)
	CXX="${longfellow_cxx}" \
	LD=${ld} \
	AR=${ar} \
	RANLIB=${ranlib} \
	CFLAGS="${longfellow_cflags} ${cflags}" \
	LDFLAGS="${ldflags}" \
	${MAKE} -C ${pwd}/lib/longfellow-zk


zk-circuit-lang:
	$(info -- Building Longfellow ZK Circuit Lanuage bindings)
	CXX="${zk-circuit-lang_cxx}" \
	LD=${ld} \
	AR=${ar} \
	RANLIB=${ranlib} \
	CXXFLAGS="${zk-circuit-lang_cxxflags} ${cflags}" \
	LDFLAGS="${ldflags}" \
	${MAKE} -C ${pwd}/lib/zk-circuit-lang


ed25519-donna:
	echo "-- Building ED25519 for EDDSA"
	CC="${ed25519_cc}" \
	AR=${ar} \
	CFLAGS="${cflags}" \
	LDFLAGS="${ldflags}" \
	$(MAKE) -C ${pwd}/lib/ed25519-donna

zstd:
	echo "-- Building ZSTD compression lib"
	CC="${zstd_cc}" \
	AR=${ar} \
	CFLAGS="${cflags}" \
	LDFLAGS="${ldflags}" \
	$(MAKE) -C ${pwd}/lib/zstd libzstd.a \
	  ZSTD_LIB_DICTBUILDER=0 ZSTD_LEGACY_SUPPORT=0

# multilevel build flags:
# MLKEM_K=2 corresponds to ML-KEM-512
# MLKEM_K=3 corresponds to ML-KEM-768
# MLKEM_K=4 corresponds to ML-KEM-1024
# MLK_MULTILEVEL_BUILD_NO_SHARED
# MLK_MULTILEVEL_BUILD_WITH_SHARED <- last build
mlkem:
	$(info -- Building MLKEM Native PQ lib)
	CC="${mlkem_cc}" \
	AR=${ar} \
	LD=${ld} \
	RANLIB=${ranlib} \
	CFLAGS="${cflags} -DMLK_NAMESPACE_PREFIX=mlkem512" \
	LDFLAGS="${mkkem_ldflags} ${ldflags}" \
	${MAKE} -C ${pwd}/lib/mlkem \
			test/build/libmlkem512.a \
			OPT=0 Q="" AUTO=0  MLKEM_K=2 \
			MLK_MULTILEVEL_BUILD_NO_SHARED=1
	CC="${mlkem_cc}" \
	AR=${ar} \
	LD=${ld} \
	RANLIB=${ranlib} \
	CFLAGS="${cflags} -DMLK_NAMESPACE_PREFIX=mlkem768" \
	LDFLAGS="${mkkem_ldflags} ${ldflags}" \
	${MAKE} -C ${pwd}/lib/mlkem \
			test/build/libmlkem768.a \
			OPT=0 Q="" AUTO=0 MLKEM_K=3 \
			MLK_MULTILEVEL_BUILD_NO_SHARED=1
	CC="${mlkem_cc}" \
	AR=${ar} \
	LD=${ld} \
	RANLIB=${ranlib} \
	CFLAGS="${cflags} -DMLK_NAMESPACE_PREFIX=mlkem1024" \
	LDFLAGS="${mkkem_ldflags} ${ldflags}" \
	${MAKE} -C ${pwd}/lib/mlkem \
			test/build/libmlkem.a \
			OPT=0 Q="" AUTO=0 MLKEM_K=4 \
			MLK_MULTILEVEL_BUILD_WITH_SHARED=1

mayo:
	$(info -- Building MAYO libs)
	CC="${mayo_cc}" \
	LD=${ld} \
	AR=${ar} \
	CFLAGS="${mayo_cflags} ${cflags}" \
	RANLIB=${ranlib} \
	LDFLAGS="${ldflags}" \
	${MAKE} -C ${pwd}/lib/mayo

src/api_hash.o src/api_sign.o src/cli-zenroom.o src/zencode-exec.o src/zen_aes.o src/zen_big.o \
	src/zen_config.o src/zen_hash.o src/zen_io.o src/zen_keyring_ingress.o src/zen_mayo.o \
	src/zen_memory.o src/zen_octet.o src/zen_p256.o src/zen_qp.o src/zen_random.o \
	src/zen_rsa.o src/zen_secp.o src/zenroom.o: src/zen_memory.h
src/zen_hash.o: src/zen_hash.h
src/zen_big.o src/zen_ecp.o src/zen_ecp2.o src/zen_octet.o src/zen_secp.o: src/zen_octet.h
src/zen_keyring_pool.o src/zen_keyring_guard.o src/zen_keyring_ingress.o src/zenroom.o: src/zen_keyring_pool.h
src/zen_keyring_pool.o: src/sfpool.h src/zen_keyring_ingress.h
src/zen_keyring_ingress.o: src/zen_keyring_ingress.h src/zen_big_factory.h
src/zen_keyring_guard.o: src/zen_keyring_guard.h src/zen_keyring_producers.h src/zen_error.h lib/lua54/src/lua.h
src/zen_keyring_producers.o: src/zen_keyring_producers.h src/zen_keyring_pool.h src/zen_keyring_rng.h src/zenroom.h \
	src/zen_big_factory.h src/zen_ecp_factory.h src/p256-m.h lib/ed25519-donna/ed25519.h lib/pqclean/fips202.h \
	lib/pqclean/dilithium2/api.h lib/pqclean/kyber512/api.h lib/pqclean/ml-dsa-44/api.h \
	lib/pqclean/sntrup761/api.h
src/zen_random.o: src/zen_keyring_rng.h src/zen_big_factory.h
src/p256-m.o: src/p256-m.h
src/zenroom.o: src/zen_keyring_guard.h src/zen_keyring_ingress.h
src/zen_keyring_pool.o src/zen_keyring_ingress.o src/zen_keyring_egress.o src/zen_keyring_guard.o src/zenroom.o: src/zen_keyring_egress.h
src/zen_keyring_egress.o: src/zen_keyring_pool.h src/zenroom.h
src/api_sign.o src/zen_hash.o src/zen_keyring_pool.o src/zen_keyring_guard.o \
	src/zen_keyring_ingress.o src/zen_qp.o src/zenroom.o: src/zenroom.h
