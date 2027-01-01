use serde_json::Value;
use zenroom::{zenroom_exec, zencode_exec, zencode_exec_extra, ZenError};

#[test]
fn shared_execution_outcomes() {
    let cases: Vec<Value> =
        serde_json::from_str(include_str!("../../../test/fixtures/execution-status.json")).unwrap();
    assert_eq!(cases.len(), 10);
    for case in &cases {
        let name = case["name"].as_str().unwrap();
        let script = case["script"].as_str().unwrap();
        let conf = case["conf"].as_str().unwrap_or_default();
        let data = case.get("data").map(Value::to_string).unwrap_or_default();
        let expected = case["status"].as_i64().unwrap() as i32;

        let results = match case["language"].as_str().unwrap() {
            "lua" => vec![("zenroom_exec", zenroom_exec(script, conf, "", &data))],
            "zencode" => vec![
                ("zencode_exec", zencode_exec(script, conf, "", &data)),
                (
                    "zencode_exec_extra",
                    zencode_exec_extra(script, conf, "", &data, "", ""),
                ),
            ],
            other => panic!("unknown fixture language {}", other),
        };
        for (api, result) in results {
            let logs = match (expected, result) {
                (0, Ok(result)) => {
                    assert_eq!(
                        result.output,
                        case["stdout"].as_str().unwrap(),
                        "{api}/{name}"
                    );
                    result.logs
                }
                (expected, Err(ZenError::Execution { status, logs })) if expected != 0 => {
                    assert_eq!(status.code(), Some(expected), "{api}/{name}");
                    logs
                }
                (_, Ok(_)) => panic!("{}/{}: unexpectedly accepted a failed operation", api, name),
                (_, Err(_)) => panic!("{}/{}: unexpected error for status {}", api, name, expected),
            };
            if let Some(diagnostic) = case["diagnostic"].as_str() {
                assert!(
                    logs.contains(diagnostic),
                    "{}/{}: missing diagnostic",
                    api,
                    name
                );
            } else {
                assert!(
                    !logs.contains("[!]"),
                    "{}/{}: unexpected error diagnostic",
                    api,
                    name
                );
            }
            if let Some(forbidden) = case["forbidden"].as_array() {
                for marker in forbidden {
                    assert!(
                        !logs.contains(marker.as_str().unwrap()),
                        "{}/{}: redaction failed",
                        api,
                        name
                    );
                }
            }
            println!("PASS {api}/{name} (status {expected})");
        }
    }

    // Both execution modes still return a fresh result after the failures above.
    let lua = zenroom_exec("print('recovered')", "", "", "").unwrap();
    assert_eq!(lua.output, "recovered\n");
    let zencode = zencode_exec_extra(
        "Given nothing\nThen print the string 'recovered'",
        "",
        "",
        "",
        "",
        "",
    )
    .unwrap();
    assert_eq!(zencode.output, "{\"output\":[\"recovered\"]}\n");
    println!("PASS recovery/lua");
    println!("PASS recovery/zencode");
}
