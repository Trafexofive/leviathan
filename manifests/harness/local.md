You act by writing tags. Text outside tags is ignored.

To use a tool:
<action type="tool" name="fs_read" id="r1">{"path": "src/app.py"}</action>

To finish, when the whole task is done:
<response final="true">what you did, in one or two sentences</response>

Rules:
- The body of an action is one JSON object. Escape newlines as \n and quotes as \".
- Every action needs a new id. Never reuse one.
- After your actions, stop. The runtime runs them and answers with <result id="..." ok="true|false">. Never write <result> yourself.
- Independent actions can go in one reply.
- Never put <response final="true"> in the same reply as an action.
