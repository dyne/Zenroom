# Zenroom-Go

Zenroom Binding for Go

## Introduction

The Go binding starts the `zencode-exec` and `lua-exec` executors. Put the executors on `PATH` before using the binding.

## Installation

Currently the bindings are only available for Linux machines, but if this is your current environment you should be able to just do:

```bash
$ go get github.com/dyne/Zenroom/bindings/golang/zenroom
```

## Usage

```go
package main

import (
  zenroom "github.com/dyne/Zenroom/bindings/golang/zenroom"
  "fmt"
)

func main() {
  genKeysScript :=
`Scenario ecdh
Given nothing
When I create the ecdh key
Then print 'keyring'
`

  result, success := zenroom.ZencodeExec(genKeysScript, "", "", "")

  if !success {
    fmt.Println(result.Logs)
    return
  }
  fmt.Println(result.Output)
}
```

Check the returned Boolean before using `ZenResult.Output`. On failure the
binding discards buffered stdout and returns diagnostics in `Logs`.
`ExitCode` carries the child exit code, or `-1` when no numeric code is
available. A host I/O failure can return `false` even if the child exits
with code zero. Code constructing `ZenResult` should use named fields.

## More Documentation

 * Zenroom documentation https://dev.zenroom.org/
 
## Contributors

The original Go bindings for Zenroom were created by [@chespinoza](https://github.com/chespinoza), later updates by [@smulube](https://github.com/smulube) and more people at [Dyne.org](https://dyne.org).
