package zenroom

import (
	"bytes"
	b64 "encoding/base64"
	"io"
	"os/exec"
)

type ZenResult struct {
	Output string
	Logs   string
	// ExitCode is -1 when the process has no numeric exit status.
	ExitCode int
}

var execCommand = exec.Command

func ZencodeExec(script string, conf string, keys string, data string) (ZenResult, bool) {
	return ZenExecExtra("zencode-exec", script, conf, keys, data, "", "")
}
func ZencodeExecExtra(script string, conf string, keys string, data string, extra string, context string) (ZenResult, bool) {
	return ZenExecExtra("zencode-exec", script, conf, keys, data, extra, context)
}
func LuaExec(script string, conf string, keys string, data string, extra string, context string) (ZenResult, bool) {
	return ZenExecExtra("lua-exec", script, conf, keys, data, extra, context)
}

func ZenExecExtra(aux string, script string, conf string, keys string, data string, extra string, context string) (ZenResult, bool) {
	execCmd := execCommand(aux)
	var stdout bytes.Buffer
	var stderr bytes.Buffer
	execCmd.Stdout = &stdout
	execCmd.Stderr = &stderr

	stdin, err := execCmd.StdinPipe()
	if err != nil {
		return ZenResult{ExitCode: -1, Logs: "could not open Zenroom input pipe"}, false
	}
	if err := execCmd.Start(); err != nil {
		_ = stdin.Close()
		return ZenResult{ExitCode: -1, Logs: "could not start Zenroom runtime"}, false
	}

	writeErr := writeRequestTo(stdin, script, conf, keys, data, extra, context)
	closeErr := stdin.Close()
	waitErr := execCmd.Wait()
	result := ZenResult{ExitCode: execCmd.ProcessState.ExitCode(), Logs: stderr.String()}
	if waitErr != nil || writeErr != nil || closeErr != nil {
		if result.Logs == "" {
			result.Logs = "Zenroom execution failed"
		}
		return result, false
	}
	result.Output = stdout.String()
	return result, true
}

func writeRequestTo(w io.Writer, script string, conf string, keys string, data string, extra string, context string) error {
	if _, err := io.WriteString(w, conf); err != nil {
		return err
	}
	if _, err := io.WriteString(w, "\n"); err != nil {
		return err
	}

	for _, field := range []string{script, keys, data, extra, context} {
		if err := writeBase64Line(w, field); err != nil {
			return err
		}
	}

	return nil
}

func writeBase64Line(w io.Writer, value string) error {
	encoder := b64.NewEncoder(b64.StdEncoding, w)
	if _, err := io.WriteString(encoder, value); err != nil {
		_ = encoder.Close()
		return err
	}
	if err := encoder.Close(); err != nil {
		return err
	}
	_, err := io.WriteString(w, "\n")
	return err
}
