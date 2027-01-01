package zenroom

import (
	"bytes"
	b64 "encoding/base64"
	"encoding/json"
	"fmt"
	"os"
	"os/exec"
	"strings"
	"testing"
)

func TestBasicCall(t *testing.T) {
	script := "print (1)"
	res, success := LuaExec(script, "", "", "", "", "")
	if !success || res.Output != "1\n" {
		t.Errorf("calling print (1), got:%s", res.Output)
	}
}

func TestVersion(t *testing.T) {
	script := "print(VERSION)"
	res, success := LuaExec(script, "", "", "", "", "")
	if !success || res.Output == "" {
		t.Fatal("expected Zenroom version output")
	}
	fmt.Printf("Zenroom version: %s\n", res.Output)
}

func TestCallStrings(t *testing.T) {
	testcases := []struct {
		label  string
		script string
		resp   string
	}{
		{
			label:  "string variable",
			script: "hello = 'Hello World!' print(hello)",
			resp:   "Hello World!\n",
		},
		{
			label:  "naked string",
			script: "print('hello')",
			resp:   "hello\n",
		},
	}
	for _, testcase := range testcases {
		t.Run(testcase.label, func(t *testing.T) {
			res, success := LuaExec(testcase.script, "", "", "", "", "")
			if !success || res.Output != testcase.resp {
				t.Errorf("calling [%s] got %s", testcase.script, res.Output)
			}
		})
	}
}

func TestMissingExecutor(t *testing.T) {
	dir := t.TempDir()
	path := os.Getenv("PATH")
	if err := os.Setenv("PATH", dir); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() {
		if err := os.Setenv("PATH", path); err != nil {
			t.Error(err)
		}
	})
	for _, name := range []string{"lua-exec", "zencode-exec"} {
		t.Run(name, func(t *testing.T) {
			result, ok := ZenExecExtra(name, "unused", "", "", "", "", "")
			if ok || result.ExitCode != -1 || result.Output != "" ||
				result.Logs != "could not start Zenroom runtime" {
				t.Fatal("expected an executor launch failure")
			}
		})
	}
}

func TestZenExecExtraCapturesOutputWithoutPipeRace(t *testing.T) {
	original := execCommand
	execCommand = func(name string, arg ...string) *exec.Cmd {
		return exec.Command("sh", "-c", "cat >/dev/null; printf 'hello\\n'; printf 'log\\n' >&2")
	}
	defer func() {
		execCommand = original
	}()

	res, success := ZenExecExtra("ignored", "print('hello')", "", "", "", "", "")
	if !success {
		t.Fatalf("expected success, got logs: %q", res.Logs)
	}
	if res.Output != "hello\n" {
		t.Fatalf("expected stdout to be captured, got %q", res.Output)
	}
	if res.Logs != "log\n" {
		t.Fatalf("expected stderr to be captured, got %q", res.Logs)
	}
}

func TestWriteRequestFormatsStreamedInput(t *testing.T) {
	var stdin bytes.Buffer

	err := writeRequestTo(&stdin, "print('hello')", "debug=1", `{"keys":"k"}`, `{"data":"d"}`, `{"extra":"e"}`, `{"context":"c"}`)
	if err != nil {
		t.Fatalf("writeRequestTo failed: %v", err)
	}

	expected := fmt.Sprintf(
		"debug=1\n%s\n%s\n%s\n%s\n%s\n",
		b64.StdEncoding.EncodeToString([]byte("print('hello')")),
		b64.StdEncoding.EncodeToString([]byte(`{"keys":"k"}`)),
		b64.StdEncoding.EncodeToString([]byte(`{"data":"d"}`)),
		b64.StdEncoding.EncodeToString([]byte(`{"extra":"e"}`)),
		b64.StdEncoding.EncodeToString([]byte(`{"context":"c"}`)),
	)
	if stdin.String() != expected {
		t.Fatalf("unexpected streamed request: got %q want %q", stdin.String(), expected)
	}
}

func TestZencode(t *testing.T) {
	script := `Scenario 'ecdh': Create the keypair
Given that I am known as 'Alice'
When I create the ecdh key
Then print the keyring`
	res, success := ZencodeExec(script, "", "", "")
	if !success {
		t.Error(res.Logs)
	}
}

func TestZencodeExtra(t *testing.T) {
	script := `Scenario 'ecdh': Create the keypair
Given I have a 'string' named 'keys'
Given I have a 'string' named 'data'
Given I have a 'string' named 'extra'
Then print data
`
	res, success := ZencodeExecExtra(script, "", `{"keys": "keys"}`, `{"data": "data"}`, `{"extra": "extra"}`, "")
	if !success {
		t.Error(res.Logs)
	}
}

func TestSharedExecutionOutcomes(t *testing.T) {
	fixture, err := os.ReadFile("../../../test/fixtures/execution-status.json")
	if err != nil {
		t.Fatal(err)
	}
	var cases []struct {
		Name, Language, Script, Conf, Stdout, Diagnostic string
		Data                                             json.RawMessage
		Status                                           int
		Forbidden                                        []string
	}
	if err := json.Unmarshal(fixture, &cases); err != nil {
		t.Fatal(err)
	}
	if len(cases) != 10 {
		t.Fatalf("expected 10 shared fixtures, got %d", len(cases))
	}
	for _, test := range cases {
		t.Run(test.Name, func(t *testing.T) {
			check := func(result ZenResult, ok bool) {
				t.Helper()
				if ok != (test.Status == 0) || result.ExitCode != test.Status {
					t.Fatalf("got status %d, success=%t; want status %d", result.ExitCode, ok, test.Status)
				}
				stdout := test.Stdout
				if test.Status != 0 {
					stdout = ""
				}
				if result.Output != stdout {
					t.Error("unexpected output")
				}
				if test.Diagnostic != "" && !strings.Contains(result.Logs, test.Diagnostic) {
					t.Error("expected diagnostic is missing")
				}
				if test.Status == 0 && strings.Contains(result.Logs, "[!]") {
					t.Error("unexpected error diagnostic")
				}
				for _, marker := range test.Forbidden {
					if strings.Contains(result.Logs, marker) || strings.Contains(result.Output, marker) {
						t.Error("diagnostic or output contains a forbidden marker")
					}
				}
			}
			switch test.Language {
			case "lua":
				check(LuaExec(test.Script, test.Conf, "", string(test.Data), "", ""))
			case "zencode":
				check(ZencodeExec(test.Script, test.Conf, "", string(test.Data)))
				check(ZencodeExecExtra(test.Script, test.Conf, "", string(test.Data), "", ""))
			default:
				t.Fatalf("unknown fixture language %q", test.Language)
			}
		})
	}

	lua, ok := LuaExec("print('recovered')", "", "", "", "", "")
	if !ok || lua.Output != "recovered\n" || lua.ExitCode != 0 {
		t.Error("failed to obtain a fresh Lua result after failure")
	}
	zencode, ok := ZencodeExec("Given nothing\nThen print the string 'recovered'", "", "", "")
	if !ok || zencode.Output != "{\"output\":[\"recovered\"]}\n" || zencode.ExitCode != 0 {
		t.Error("failed to obtain a fresh Zencode result after failure")
	}
}

func TestInputWriteFailureDiscardsOutput(t *testing.T) {
	original := execCommand
	execCommand = func(name string, arg ...string) *exec.Cmd {
		return exec.Command("sh", "-c", "exec 0<&-; printf 'incomplete request\\n'")
	}
	t.Cleanup(func() { execCommand = original })

	result, ok := ZenExecExtra("ignored", strings.Repeat("x", 1<<20), "", "", "", "", "")
	if ok || result.Output != "" || result.ExitCode != 0 || result.Logs == "" {
		t.Fatal("expected a host input failure and discarded output after the child exited zero")
	}
}

// func BenchmarkBasicPrint(b *testing.B) {
// 	script := []byte(`print ('hello')`)
// 	for n := 0; n < b.N; n++ {
// 		_, _ = ZenroomExec(script)
// 	}
// }

// func BenchmarkBasicKeyandEncrypt(b *testing.B) {
// 	script := []byte(`
// 	msg = str(DATA)
// 	kr = ECDH.new()
// 	kr:keygen()
// 	encrypted = ECDH.encrypt(kr, kr:public(), msg, kr:public())
// 	print (encrypted)
// 	`)
// 	data := []byte(`temperature:25.1`)

// 	for n := 0; n < b.N; n++ {
// 		_, _ = ZenroomExec(script, WithData(data))
// 	}
// }

// func ExampleZenroomExec() {
// 	script := []byte(`print("hello")`)
// 	res, _ := ZenroomExec(script)
// 	fmt.Println(string(res))
// 	// Output: hello
// }
