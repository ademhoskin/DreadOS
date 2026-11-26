type result = { status : int; output : string }

exception Child_failure of string

let child_environment () =
  let keep =
    Array.to_list (Unix.environment ())
    |> List.filter (fun entry ->
        (not (String.starts_with ~prefix:"LC_ALL=" entry))
        && not (String.starts_with ~prefix:"LANG=" entry))
  in
  Array.of_list (keep @ [ "LC_ALL=C"; "LANG=C" ])

let read_all descriptor =
  let buffer = Buffer.create 4096 in
  let chunk = Bytes.create 4096 in
  let rec loop () =
    match Unix.read descriptor chunk 0 (Bytes.length chunk) with
    | 0 -> ()
    | count ->
        Buffer.add_subbytes buffer chunk 0 count;
        loop ()
    | exception Unix.Unix_error (Unix.EINTR, _, _) -> loop ()
    | exception Unix.Unix_error _ -> ()
  in
  loop ();
  Buffer.contents buffer

let rec wait pid =
  match Unix.waitpid [] pid with
  | _, status -> status
  | exception Unix.Unix_error (Unix.EINTR, _, _) -> wait pid

(* [Unix.waitpid] reports [WSIGNALED] with a [Sys.signal] constant, and those
   are negative for the portable signals ([Sys.sigterm = -11]). The C++ harness
   decodes the POSIX status, so a SIGTERM death is 143 there and 117 here
   unless the encoding is converted first. Linux x86-64 is the only target, so
   the table is POSIX signal numbers on that platform; a signal OCaml passes
   through unchanged (a real-time signal, for example) is already POSIX. *)
let posix_signal_numbers =
  [
    (Sys.sigabrt, 6);
    (Sys.sigalrm, 14);
    (Sys.sigbus, 7);
    (Sys.sigchld, 17);
    (Sys.sigcont, 18);
    (Sys.sigfpe, 8);
    (Sys.sighup, 1);
    (Sys.sigill, 4);
    (Sys.sigint, 2);
    (Sys.sigkill, 9);
    (Sys.sigpipe, 13);
    (Sys.sigpoll, 29);
    (Sys.sigprof, 27);
    (Sys.sigquit, 3);
    (Sys.sigsegv, 11);
    (Sys.sigstop, 19);
    (Sys.sigsys, 31);
    (Sys.sigterm, 15);
    (Sys.sigtrap, 5);
    (Sys.sigtstp, 20);
    (Sys.sigttin, 21);
    (Sys.sigttou, 22);
    (Sys.sigurg, 23);
    (Sys.sigusr1, 10);
    (Sys.sigusr2, 12);
    (Sys.sigvtalrm, 26);
    (Sys.sigwinch, 28);
    (Sys.sigxcpu, 24);
    (Sys.sigxfsz, 25);
  ]

let posix_signal_number signal =
  if signal >= 0 then signal
  else Option.value (List.assoc_opt signal posix_signal_numbers) ~default:0

let decode_wait_status = function
  | Unix.WEXITED code -> code
  | Unix.WSIGNALED signal -> 128 + posix_signal_number signal
  | Unix.WSTOPPED _ -> -1

let write_and_die descriptor message =
  (try
     let length = String.length message in
     ignore (Unix.write_substring descriptor message 0 length)
   with Unix.Unix_error _ -> ());
  Unix._exit 127

let spawn child =
  let directory = Tree.root () in
  let environment = child_environment () in
  let error_read, error_write = Unix.pipe () in
  Unix.set_close_on_exec error_write;
  match Unix.fork () with
  | 0 ->
      Unix.close error_read;
      (try
         (try Unix.chdir directory
          with Unix.Unix_error (error, _, _) ->
            raise
              (Child_failure
                 ("cannot enter " ^ directory ^ ": " ^ Unix.error_message error)));
         child environment
       with Child_failure message -> write_and_die error_write message);
      Unix._exit 127
  | pid ->
      Unix.close error_write;
      let error = read_all error_read in
      Unix.close error_read;
      (pid, error)

let exec program command environment =
  try Unix.execvpe program (Array.of_list command) environment
  with Unix.Unix_error (error, _, _) ->
    raise
      (Child_failure
         ("cannot start " ^ program ^ ": " ^ Unix.error_message error))

let program_of command =
  match command with
  | program :: _ -> program
  | [] -> raise (Error.usage "empty command")

type capture = { pid : int; read_end : Unix.file_descr }

let start_capture command =
  let program = program_of command in
  let read_end, write_end = Unix.pipe () in
  (* A later capture forks while this pipe is still open. The child only needs
     the write end it dup2s onto stdout; keep the originals out of every exec. *)
  Unix.set_close_on_exec read_end;
  Unix.set_close_on_exec write_end;
  let pid, error =
    spawn (fun environment ->
        Unix.dup2 write_end Unix.stdout;
        Unix.dup2 write_end Unix.stderr;
        Unix.close read_end;
        Unix.close write_end;
        exec program command environment)
  in
  Unix.close write_end;
  if error <> "" then begin
    Unix.close read_end;
    ignore (wait pid);
    raise (Error.usage error)
  end;
  { pid; read_end }

let finish_capture job =
  let output = read_all job.read_end in
  Unix.close job.read_end;
  let status = decode_wait_status (wait job.pid) in
  { status; output }

let capture command = finish_capture (start_capture command)

let run_inherited command =
  let program = program_of command in
  let pid, error =
    spawn (fun environment -> exec program command environment)
  in
  let status = decode_wait_status (wait pid) in
  if error <> "" then raise (Error.usage error);
  status

let run_checked command =
  let status = run_inherited command in
  if status <> 0 then
    raise
      (Error.fail
         ("command failed with status " ^ string_of_int status ^ ": "
        ^ String.concat " " command))

let run_redirected command log =
  let program = program_of command in
  let pid, error =
    spawn (fun environment ->
        let null = Unix.openfile "/dev/null" [ Unix.O_RDONLY ] 0 in
        Unix.dup2 null Unix.stdin;
        Unix.close null;
        let target =
          try
            Unix.openfile log
              [ Unix.O_WRONLY; Unix.O_CREAT; Unix.O_TRUNC ]
              0o644
          with Unix.Unix_error (error, _, _) ->
            raise
              (Child_failure
                 ("cannot redirect to " ^ log ^ ": " ^ Unix.error_message error))
        in
        Unix.dup2 target Unix.stdout;
        Unix.dup2 target Unix.stderr;
        Unix.close target;
        exec program command environment)
  in
  let status = decode_wait_status (wait pid) in
  if error <> "" then raise (Error.usage error);
  status

let on_path binary =
  match Sys.getenv_opt "PATH" with
  | None -> false
  | Some path ->
      let executable directory =
        if directory = "" then false
        else
          let candidate = Filename.concat directory binary in
          match Unix.stat candidate with
          | stat ->
              stat.Unix.st_kind = Unix.S_REG
              && stat.Unix.st_perm land 0o111 <> 0
          | exception Unix.Unix_error _ -> false
      in
      List.exists executable (String.split_on_char ':' path)
