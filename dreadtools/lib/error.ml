type exit_code = Pass | Fail | Usage | Missing

let to_int = function Pass -> 0 | Fail -> 1 | Usage -> 2 | Missing -> 78

exception Tool_error of exit_code * string

let usage message = Tool_error (Usage, message)
let fail message = Tool_error (Fail, message)
let missing message = Tool_error (Missing, message)
