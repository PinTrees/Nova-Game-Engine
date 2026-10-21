using System.Collections;
using NovaEngine;
using NovaEngine.InputSystem;
using NovaEngine.InputSystem.LowLevel;

// 플레이어 (안드로이드 · 웹) 기능 검사: 스킨 천 (치마 · 망토), Starter Assets 차 (스크립트 입력 — 곧게 달린 뒤 오른쪽으로 꺾어도 서 있는지) · 래그돌 표적 (광선),
//  낮 · 밤 (밤 22 시 → NightLight 가로등), Input System (코드로 만든 동작 + 가상 게임패드 — 실제 입력 없이).
//  로그: "FeatureProbe start …", "FeatureProbe done …"
public class FeaturesPlayerProbe : MonoBehaviour
{
    static string F(float v) => v.ToString("F2", System.Globalization.CultureInfo.InvariantCulture);

    // Input System: 가상 패드의 South 를 누르면 Button 동작이 그 프레임에 눌림, 왼 스틱 → Value 동작 (데드존 뒤 값)
    static string InputCheck()
    {
        var pad = InputSystem.AddDevice<Gamepad>("ProbePad");
        var jump = new InputAction("Jump", InputActionType.Button, "<Gamepad>/buttonSouth");
        var move = new InputAction("Move", InputActionType.Value, "<Gamepad>/leftStick", expectedControlType: "Vector2");
        jump.Enable();
        move.Enable();
        InputSystem.QueueStateEvent(pad, new GamepadState(GamepadButton.South) { leftStick = new Vector2(1f, 0f) });
        InputSystem.Update();
        bool pressed = jump.WasPressedThisFrame();
        float x = move.ReadValue<Vector2>().x;
        InputSystem.QueueStateEvent(pad, new GamepadState());
        InputSystem.Update();
        bool released = jump.WasReleasedThisFrame();
        jump.Disable(); move.Disable();
        jump.Dispose(); move.Dispose();
        InputSystem.RemoveDevice(pad);
        return $"{pressed},{released},{F(x)}";
    }

    static void Span(Cloth c, out float top, out float bottom)
    {
        top = -99f; bottom = 99f;
        if (c == null) return;
        var t = c.transform;
        foreach (var lp in c.vertices)
        {
            var p = t.TransformPoint(lp);
            top = Mathf.Max(top, p.y);
            bottom = Mathf.Min(bottom, p.y);
        }
    }

    IEnumerator Start()
    {
        yield return new WaitForSeconds(1.0f);
        var skirtGo = GameObject.Find("Skirt");
        var capeGo = GameObject.Find("Cape");
        var skirt = skirtGo != null ? skirtGo.GetComponent<Cloth>() : null;
        var cape = capeGo != null ? capeGo.GetComponent<Cloth>() : null;
        // 느린 기기 (MuMu) 는 첫 프레임이 길어 첫 물리 스텝 (천을 만든다) 이 늦다 — 시뮬레이션이 시작될 때까지 (5 초까지)
        float wait0 = Time.time;
        while ((skirt == null || !skirt.isSimulating || cape == null || !cape.isSimulating) && Time.time - wait0 < 5f)
            yield return null;
        Span(skirt, out float sTop0, out float sBot0);
        var carGo = GameObject.Find("Car");
        var car = carGo != null ? carGo.GetComponent<StarterAssets.CarController>() : null;
        if (car != null) { car.readKeyboard = false; car.throttle = 1f; }
        var dummy = GameObject.Find("Dummy");
        var target = dummy != null ? dummy.GetComponent<StarterAssets.RagdollTarget>() : null;
        var shooter = Camera.main != null ? Camera.main.GetComponent<StarterAssets.RagdollShooter>() : null;
        bool hit = false;
        if (dummy != null && shooter != null)
        {
            shooter.readMouse = false;
            var chest = dummy.GetComponent<Animator>().GetBonePosition(HumanBodyBones.Chest);
            hit = shooter.Shoot(new Ray(chest + new Vector3(0f, 0f, -2f), Vector3.forward));
        }
        DayNight.paused = true;
        DayNight.timeOfDay = 22f;
        string input = InputCheck();
        Debug.Log($"FeatureProbe start platform={Application.platform} cloth={(skirt != null && skirt.isSimulating)},{(cape != null && cape.isSimulating)} skirtTop={F(sTop0)} car={car != null} shot={hit} daynight={DayNight.exists} input={input}");

        // 차: 2 초 곧게 → 1.5 초 오른쪽 끝까지 (느린 기기 = 프레임마다 물리 스텝 여럿 — 바퀴가 지난 자세로 땅을 재면 여기서 뒤집혔다)
        yield return new WaitForSeconds(2.0f);
        float yaw0 = carGo != null ? carGo.transform.eulerAngles.y : 0f;
        if (car != null) car.steer = 1f;
        yield return new WaitForSeconds(1.5f);
        float turned = carGo != null ? Mathf.DeltaAngle(yaw0, carGo.transform.eulerAngles.y) : 0f;
        float carUp = carGo != null ? carGo.transform.up.y : 0f;
        Span(skirt, out float sTop1, out float sBot1);
        float pelvisY = 9f;
        if (dummy != null)
            foreach (var rb in dummy.GetComponentsInChildren<Rigidbody>())
                if (rb.gameObject.name.Contains("Pelvis")) pelvisY = rb.position.y;
        var lampGo = GameObject.Find("Lamp");
        var lamp = lampGo != null ? lampGo.GetComponent<NightLight>() : null;
        Debug.Log($"FeatureProbe done skirt={F(sTop0)}>{F(sTop1)},{F(sBot0)}>{F(sBot1)} car={(car != null ? F(car.speed) : "none")},{(car != null ? car.groundedWheels : 0)} turn={F(turned)},{F(carUp)} ragdoll={(target != null && target.down)},{F(pelvisY)} night={DayNight.isNight},{(lamp != null && lamp.isOn)}");
    }
}
