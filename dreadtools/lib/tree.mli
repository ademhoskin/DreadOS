(** The repository index: every file under the root except build output and VCS
    metadata. Gate presence is decided from what is on disk, never from a flag,
    so a tier cannot be green because someone remembered to set an option.

    Paths are relative to {!root} and use ['/'] separators on every platform
    this harness runs on. *)

val root : unit -> string
(** [$DREAD_ROOT] when set, else the first ancestor of the working directory
    that holds both a [dread] shim and a [CMakeLists.txt]. Resolved once. Raises
    [Error.Tool_error] with {!Error.Missing} when neither exists. *)

val files : unit -> string list
(** The index: every regular file under {!root}, relative, sorted by byte
    comparison. Resolved once. Symlinks are not followed into directories (a
    directory symlink is neither entered nor indexed), while a symlink to a
    regular file is indexed under its link name, matching the C++
    [recursive_directory_iterator]. A nested directory that cannot be read is
    skipped; only an unreadable root is fatal. *)

val under : string -> string list -> bool
(** [under directory suffixes] is true when an indexed file starts with
    [directory] and ends with one of [suffixes]. *)

val has_file : string -> bool
(** [has_file relative] is true when [root/relative] is a regular file. *)

val list : string -> string list -> string list
(** Indexed files under [directory] whose name ends with a suffix. *)

val find_root : start:string -> env_root:string -> string option
(** The pure root search. [env_root] non-empty wins after normalisation;
    otherwise walk the ancestors of [start]. *)

val matches_suffix : string -> string list -> bool
(** True when the file name ends with one of the suffixes. *)

val starts_with : string -> string -> bool
(** Path-prefix test on component boundaries: [/a/b] starts with [/a] but not
    with [/ab]. *)

val any_under : string list -> string -> string list -> bool
(** {!under} over an explicit index, for the host tests. *)
