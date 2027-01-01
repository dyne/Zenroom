#!/usr/bin/env bash
set -Eeuo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
entropy_pattern='(randombytes|RAND_bytes|getrandom|arc4random(_buf)?)[[:space:]]*\('
direct_getrandom='(^|[^[:alnum:]_])getrandom[[:space:]]*\('
backend_pattern='(RAND_byte|RAND_clean|OCT_rand|CREATE_CSPRNG|KILL_CSPRNG)[[:space:]]*\(|AMCL_\(RAND_seed\)[[:space:]]*\('
generator_pattern='(->|\.)[[:space:]]*random_generator'
global_context_pattern='zen_get_global_context[[:space:]]*\('
sailfish_include='^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]sfpool\.h[">]'
sailfish_owner="$root/src/zen_keyring_pool"

# Runtime bridges must not retain relocations to a direct OS-RNG entry point or
# to a legacy vendor convenience API.  The vendor archives deliberately retain
# such APIs for upstream ABI compatibility; they are classified below and are
# not reachable from a registered Zenroom bridge.
runtime_forbidden='(randombytes|PQCLEAN_(DILITHIUM2|KYBER512|SNTRUP761)_CLEAN_crypto_(sign_keypair|kem_keypair)|mayo_sign_signature|run_mdoc_prover)([-+[:space:]]|$)'
runtime_objects=(
    src/zen_qp.o
    src/zen_mayo.o
    src/zen_longfellow.o
    src/zen_keyring_producers.o
)

match_lines() {
    local expression=$1
    if command -v rg >/dev/null 2>&1; then
        rg "$expression"
    else
        grep -E "$expression"
    fi
}

search_sources() {
    local path=$1
    local expression=$2
    if command -v rg >/dev/null 2>&1; then
        rg -n --glob '*.[ch]' --glob '*.cc' --glob '*.cpp' "$expression" "$path"
    else
        find "$path" -type f \( -name '*.c' -o -name '*.h' -o \
            -name '*.cc' -o -name '*.cpp' \) \
            -exec grep -EnH "$expression" {} +
    fi
}

audit_sailfish_includes() {
    local path=$1 hits hit
    hits=$(search_sources "$path" "$sailfish_include" || true)
    while IFS= read -r hit; do
        [[ -z $hit ]] && continue
        case "$hit" in
            "$sailfish_owner.c:"*) ;;
            *) printf 'Sailfish included outside the keyring allocator: %s\n' "$hit" >&2; return 1 ;;
        esac
    done <<< "$hits"
}

verify_sailfish_pin() (
    cd "$root"
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum -c src/sfpool.sha256
    else
        shasum -a 256 -c src/sfpool.sha256
    fi
)

audit_entropy_bypass() {
    local path=$1
    local source_root=${2:-"$root/src"}
    local hits
    hits=$(search_sources "$path" "$entropy_pattern" || true)
    while IFS= read -r hit; do
        [[ -z $hit ]] && continue
        if [[ $hit =~ $direct_getrandom ]]; then
            # Sailfish owns release entropy independently of the VM's PRNG.
            case "$hit" in
                "$root/src/sfpool.h:"*":    ssize_t count = getrandom(dst, request, GRND_NONBLOCK);") continue ;;
                *) printf 'forbidden direct getrandom: %s\n' "$hit" >&2; return 1 ;;
            esac
        fi
        case "$hit" in
            # Android before API 28 uses Bionic for the same pinned Sailfish wipe.
            "$root/src/sfpool.h:"*":  arc4random_buf(dst, size);") ;;
            "$source_root/randombytes.c":*) ;;
            "$source_root/randombytes.h":*) ;;
            "$source_root/zen_random.c":*) ;;
            *) printf 'forbidden RNG bypass: %s\n' "$hit" >&2; return 1 ;;
        esac
    done <<< "$hits"
}

audit_backend_bypass() {
    local path=$1
    local hits hit
    hits=$(search_sources "$path" "$backend_pattern" || true)
    while IFS= read -r hit; do
        [[ -z $hit ]] && continue
        case "$hit" in
            # Sole compatibility-backend implementation.
            "$root/src/zen_random.c":*) ;;
            *) printf 'forbidden direct backend RNG access: %s\n' "$hit" >&2; return 1 ;;
        esac
    done <<< "$hits"
}

audit_global_context_access() {
    local path=$1
    local hits hit
    hits=$(search_sources "$path" "$global_context_pattern" || true)
    while IFS= read -r hit; do
        [[ -z $hit ]] && continue
        case "$hit" in
            # Compatibility implementation and declaration only.  Runtime
            # consumers must recover their owning context from lua_State.
            "$root/src/zen_error.c":*|"$root/src/zen_error.h":*) ;;
            *) printf 'forbidden process-global VM context access: %s\n' "$hit" >&2; return 1 ;;
        esac
    done <<< "$hits"
}

audit_generator_access() {
    local path=$1
    local allowed_root=${2:-}
    local hits hit source_file source_line
    local big_count=0 ecdh_count=0 rsa_count=0
    [[ -n $allowed_root ]] || allowed_root="$root/src"
    hits=$(search_sources "$path" "$generator_pattern" || true)
    while IFS= read -r hit; do
        [[ -z $hit ]] && continue
        source_file=${hit%%:*}
        source_line=${hit#*:}
        source_line=${source_line#*:}
        source_line=${source_line#"${source_line%%[![:space:]]*}"}
        source_line=${source_line%"${source_line##*[![:space:]]}"}
        case "$source_file" in
            # Backend implementation and VM lifecycle ownership.
            "$root/src/zen_random.c"|"$root/src/zenroom.c") ;;
            # Milagro APIs with an unavoidable csprng* ABI.  These are kept
            # expression- and count-specific so new consumers cannot silently
            # join the allowlist merely by living in an approved file.
            "$allowed_root/zen_big.c")
                case "$source_line" in
                    'BIG_randomnum(res->val,modulus->val,Z->random_generator);'|\
                    'BIG_randomnum(res->val,(chunk*)CURVE_Order,Z->random_generator);')
                        big_count=$((big_count + 1)) ;;
                    *) printf 'forbidden opaque RNG expression: %s\n' "$hit" >&2; return 1 ;;
                esac ;;
            "$allowed_root/zen_ecdh.c")
                case "$source_line" in
                    '(*ECDH.ECP__KEY_PAIR_GENERATE)(Z->random_generator,sk,pk);'|\
                    '(*ECDH.ECP__SP_DSA)( max_size, Z->random_generator, NULL,'|\
                    '((int)n, Z->random_generator, NULL,')
                        ecdh_count=$((ecdh_count + 1)) ;;
                    *) printf 'forbidden opaque RNG expression: %s\n' "$hit" >&2; return 1 ;;
                esac ;;
            "$allowed_root/zen_rsa.c")
                case "$source_line" in
                    'csprng *RNG = Z->random_generator;'|\
                    'csprng *RNG = Z-> random_generator;')
                        rsa_count=$((rsa_count + 1)) ;;
                    *) printf 'forbidden opaque RNG expression: %s\n' "$hit" >&2; return 1 ;;
                esac ;;
            *) printf 'forbidden opaque RNG generator access: %s\n' "$hit" >&2; return 1 ;;
        esac
    done <<< "$hits"
    if (( big_count != 3 || ecdh_count != 3 || rsa_count != 2 )); then
        printf 'unexpected opaque RNG access counts: zen_big=%d zen_ecdh=%d zen_rsa=%d (expected 3, 3, 2)\n' \
            "$big_count" "$ecdh_count" "$rsa_count" >&2
        return 1
    fi
}

audit_backend_relocations() {
    local dir=${1:-"$root/src"}
    local object hits
    for object in "$dir"/*.o; do
        [[ -f $object ]] || continue
        if [[ $object != "$dir/zen_keyring_pool.o" ]]; then
            hits=$(nm -u "$object" | match_lines '[[:space:]](getrandom|arc4random_buf)(@|$)' || true)
            if [[ -n $hits ]]; then
                printf 'Sailfish entropy relocation outside the keyring allocator: %s\n' "$object" >&2
                return 1
            fi
        fi
        [[ $object == "$dir/zen_random.o" ]] && continue
        hits=$(nm -u "$object" | match_lines \
            '(RAND_byte|AMCL_RAND_seed|RAND_clean|OCT_rand)([-+[:space:]]|$)' || true)
        if [[ -n $hits ]]; then
            printf 'forbidden direct backend RNG relocation in %s:\n%s\n' \
                "$object" "$hits" >&2
            return 1
        fi
    done
}

audit_runtime_object() {
    local object=$1
    local hits
    hits=$(objdump -r "$object" | match_lines "$runtime_forbidden" || true)
    if [[ -n $hits ]]; then
        printf 'forbidden reachable RNG relocation in %s:\n%s\n' "$object" "$hits" >&2
        return 1
    fi
}

audit_runtime_relocations() {
    local object
    for object in "${runtime_objects[@]}"; do
        # Source-only runs have no build products. CI invokes this gate after
        # building, where every registered bridge must be present.
        [[ -f $root/$object ]] || continue
        audit_runtime_object "$root/$object"
    done
}

audit_archive_residues() {
    # Classified, unregistered upstream compatibility residues:
    # - pqclean: SNTRUP system-RNG wrapper;
    # - MAYO: legacy no-randomizer signing/keygen wrappers;
    # - Longfellow: SecureRandomEngine used only by the legacy C ABI wrapper.
    #   The old generator-backed BATS fixture is intentionally disabled, so it
    #   is not a compatibility gate; CallbackRandomEngine has fixture-free
    #   ASan replay/different-seed/failure coverage in test/api/rng.bats.
    # The relocation audit above is the reachability authority for Zenroom.
    local hits hit
    hits=$(nm -A "$root/lib/pqclean/libqpz.a" "$root/lib/mayo/libmayo.a" \
        "$root/lib/longfellow-zk/liblongfellow-zk.a" 2>/dev/null |
        awk '$2 == "U" && $3 == "randombytes" { print $1 }' || true)
    while IFS= read -r hit; do
        [[ -z $hit ]] && continue
        case "$hit" in
            "$root/lib/pqclean/libqpz.a":kem.o:|\
            "$root/lib/mayo/libmayo.a":mayo.o:|\
            "$root/lib/longfellow-zk/liblongfellow-zk.a":crypto.cc.o:) ;;
            *) printf 'unclassified archive RNG residue: %s\n' "$hit" >&2; return 1 ;;
        esac
    done <<< "$hits"
}

if [[ ${1:-} == --self-test ]]; then
    scratch=$(mktemp -d)
    trap 'rm -rf "$scratch"' EXIT
    printf 'void example(void) { randombytes(0, 1); }\n' > "$scratch/forbidden.c"
    if audit_entropy_bypass "$scratch"; then
        printf '%s\n' 'RNG bypass self-test unexpectedly passed' >&2
        exit 1
    fi
    mkdir "$scratch/arc4random"
    cat > "$scratch/arc4random/forbidden.c" <<'EOF'
#include <stdlib.h>
void example(void *dst, size_t size) {
  arc4random_buf(dst, size);
}
EOF
    if audit_entropy_bypass "$scratch/arc4random"; then
        printf '%s\n' 'arc4random_buf bypass self-test unexpectedly passed' >&2
        exit 1
    fi
    printf '#include <amcl.h>\nvoid example(csprng *r) { (void)RAND_byte(r); }\n' \
        > "$scratch/forbidden-backend.c"
    if audit_backend_bypass "$scratch"; then
        printf '%s\n' 'Backend RNG bypass self-test unexpectedly passed' >&2
        exit 1
    fi
    printf '#include <zenroom.h>\nvoid example(zenroom_t *z) { (void)z->random_generator; }\n' \
        > "$scratch/forbidden-generator.c"
    if audit_generator_access "$scratch"; then
        printf '%s\n' 'Opaque generator access self-test unexpectedly passed' >&2
        exit 1
    fi
    mkdir "$scratch/global-context"
    printf 'void example(void) { (void)zen_get_global_context(); }\n' \
        > "$scratch/global-context/forbidden.c"
    if audit_global_context_access "$scratch/global-context"; then
        printf '%s\n' 'Global VM context self-test unexpectedly passed' >&2
        exit 1
    fi
    mkdir "$scratch/allowlisted"
    printf '%s\n' \
        'BIG_randomnum(res->val,modulus->val,Z->random_generator);' \
        'BIG_randomnum(res->val,modulus->val,Z->random_generator);' \
        'BIG_randomnum(res->val,(chunk*)CURVE_Order,Z->random_generator);' \
        > "$scratch/allowlisted/zen_big.c"
    printf '%s\n' \
        '(*ECDH.ECP__KEY_PAIR_GENERATE)(Z->random_generator,sk,pk);' \
        '(*ECDH.ECP__SP_DSA)( max_size, Z->random_generator, NULL,' \
        '((int)n, Z->random_generator, NULL,' \
        > "$scratch/allowlisted/zen_ecdh.c"
    printf '%s\n' \
        'csprng *RNG = Z->random_generator;' \
        'csprng *RNG = Z-> random_generator;' \
        > "$scratch/allowlisted/zen_rsa.c"
    if ! audit_generator_access "$scratch/allowlisted" "$scratch/allowlisted"; then
        printf '%s\n' 'Valid opaque generator fixture unexpectedly failed' >&2
        exit 1
    fi
    printf '%s\n' 'BIG_randomnum(res->val,modulus->val,Z->random_generator);' \
        >> "$scratch/allowlisted/zen_big.c"
    if audit_generator_access "$scratch/allowlisted" "$scratch/allowlisted"; then
        printf '%s\n' 'Opaque generator count self-test unexpectedly passed' >&2
        exit 1
    fi
    printf 'extern int randombytes(void *, unsigned long); void example(void) { randombytes(0, 1); }\n' > "$scratch/forbidden-relocation.c"
    ${CC:-cc} -c "$scratch/forbidden-relocation.c" -o "$scratch/forbidden-relocation.o"
    if audit_runtime_object "$scratch/forbidden-relocation.o"; then
        printf '%s\n' 'RNG relocation self-test unexpectedly passed' >&2
        exit 1
    fi
    printf '#include <sfpool.h>\n' > "$scratch/forbidden-sailfish.c"
    if audit_sailfish_includes "$scratch"; then
        printf '%s\n' 'Sailfish include self-test unexpectedly passed' >&2
        exit 1
    fi
    if [[ $(uname -s) == Linux ]]; then
        ${CC:-cc} -c "$scratch/arc4random/forbidden.c" -o "$scratch/arc4random/forbidden.o"
        if audit_backend_relocations "$scratch/arc4random"; then
            printf '%s\n' 'arc4random_buf relocation self-test unexpectedly passed' >&2
            exit 1
        fi
        mkdir "$scratch/pool-owner"
        verify_sailfish_pin
        local_milagro="$root/lib/milagro-crypto-c"
        milagro_include="$local_milagro/build/include"
        if [[ ! -r $milagro_include/amcl.h ]]; then
            cmake -S "$local_milagro" -B "$scratch/milagro" -DAMCL_PREFIX=AMCL_
            milagro_include="$scratch/milagro/include"
        fi
        ${CC:-cc} -I"$root/src" -I"$local_milagro/include" -I"$milagro_include" \
            -c "$sailfish_owner.c" -o "$scratch/pool-owner/zen_keyring_pool.o"
        nm -u "$scratch/pool-owner/zen_keyring_pool.o" | match_lines '[[:space:]]getrandom$'
        audit_backend_relocations "$scratch/pool-owner"
        printf '#include <sys/random.h>\nvoid example(void) { unsigned char byte; (void)getrandom(&byte, 1, GRND_NONBLOCK); }\n' \
            > "$scratch/pool-owner/zen_random.c"
        if audit_entropy_bypass "$scratch/pool-owner" "$scratch/pool-owner"; then
            printf '%s\n' 'direct getrandom source self-test unexpectedly passed' >&2
            exit 1
        fi
        ${CC:-cc} -c "$scratch/pool-owner/zen_random.c" -o "$scratch/pool-owner/zen_random.o"
        if audit_backend_relocations "$scratch/pool-owner"; then
            printf '%s\n' 'direct getrandom relocation self-test unexpectedly passed' >&2
            exit 1
        fi
    fi
    exit 0
fi

verify_sailfish_pin
audit_sailfish_includes "$root/src"
audit_entropy_bypass "$root/src"
audit_backend_bypass "$root/src"
audit_global_context_access "$root/src"
audit_generator_access "$root/src"
audit_backend_relocations
audit_runtime_relocations
audit_archive_residues
if [[ -f $root/libzenroom.so ]]; then
    undefined=$(nm -D --undefined-only "$root/libzenroom.so")
    if match_lines 'RAND_bytes|arc4random' <<< "$undefined" | grep -Ev '[[:space:]]arc4random_buf(@|$)' >/dev/null; then
        printf '%s\n' 'forbidden unresolved OS RNG symbol in libzenroom.so' >&2
        exit 1
    fi
    for symbol in getrandom arc4random_buf; do
        if match_lines "[[:space:]]${symbol}(@|$)" <<< "$undefined" >/dev/null &&
            ! { [[ -f $sailfish_owner.o ]] && nm -u "$sailfish_owner.o" | match_lines "[[:space:]]${symbol}$" >/dev/null; }; then
            printf 'unresolved %s has no Sailfish owner in libzenroom.so\n' "$symbol" >&2
            exit 1
        fi
    done
fi
